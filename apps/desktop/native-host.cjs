"use strict";
// MixSpan native audio control service. StdIO protocol runs locally without
// a listening TCP port and never grants Node.js access to the renderer.
const {spawn} = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");

const SOURCES = new Set(["Mic","Game","Chat","Music","Browser","System","Sampler","Line"]);
const BUSES = new Set(["Monitor","Broadcast","ChatMic","Recorder"]);
const MAX_PENDING = 32;
const REQUEST_TIMEOUT = 3500;

function nativeBinary({packaged=false,resourcesPath=process.resourcesPath||""}={}) {
  const filename = process.platform === "win32" ? "mixspan-audio-host.exe" : "mixspan-audio-host";
  const root = packaged ?
    path.join(resourcesPath,"native-host","bin") :
    path.resolve(__dirname,"../../build/native-host/stage/bin");
  return path.join(root,filename);
}

function nativeCommand(data) {
  if (!data || typeof data !== "object") throw new TypeError("Invalid native control payload");
  const {type,source,bus,value} = data;
  if (type === "monitorStop") return "MONITOR_STOP";
  if (type === "monitorStart") {
    const {captureIndex,playbackIndex,inputChannel} = data;
    const valid = (n,max) => Number.isInteger(n) && n >= 0 && n <= max;
    if (!valid(captureIndex,255) || !valid(playbackIndex,255) ||
        !valid(inputChannel,31)) {
      throw new RangeError("Invalid physical input, output or channel");
    }
    return "MONITOR_START " + captureIndex + " " +
      playbackIndex + " " + inputChannel;
  }
  const numeric = Number(value);
  if (!Number.isFinite(numeric) || numeric < 0 || numeric > 1) {
    throw new RangeError("Gain or mute must be finite and between 0 and 1");
  }
  if (type === "send" && SOURCES.has(source) && BUSES.has(bus)) {
    if (source === "Mic" && bus === "Monitor" && numeric > 0.15) {
      throw new RangeError("Mic monitoring send is limited to 15% until a proper limiter and live safety tests are complete");
    }
    return "SEND " + source + " " + bus + " " + numeric;
  }
  if (type === "sourceGain" && SOURCES.has(source)) {
    return "SOURCE_GAIN " + source + " - " + numeric;
  }
  if (type === "sourceMute" && SOURCES.has(source)) {
    return "SOURCE_MUTE " + source + " - " + (numeric ? 1 : 0);
  }
  if (type === "busGain" && BUSES.has(bus)) {
    return "BUS_GAIN - " + bus + " " + numeric;
  }
  if (type === "busMute" && BUSES.has(bus)) {
    return "BUS_MUTE - " + bus + " " + (numeric ? 1 : 0);
  }
  throw new TypeError("Unknown native control operation");
}

class NativeHost {
  constructor(file, {now = () => performance.now()} = {}) {
    this.now = now;
    this.retryDelay = 0;
    this.retryAt = 0;
    this.file = file;
    this.child = null;
    this.buffer = "";
    this.pending = [];
    this.error = "Native backend is not running";
    this.closed = false;
    this.shuttingDown = false;
    this.cachedDiscovery = null;
    this.lastDiscovery = 0;
    this.discoveryRevision = 0;
  }
  invalidateDevices() {
    this.discoveryRevision++;
    this.cachedDiscovery = null;
    this.lastDiscovery = 0;
  }
  deferRestart() {
    this.retryDelay = Math.min(30000, this.retryDelay ? this.retryDelay * 2 : 1000);
    this.retryAt = this.now() + this.retryDelay;
  }
  start() {
    if (this.shuttingDown) return false;
    if (this.child) return true;
    if (this.now() < this.retryAt) return false;
    if (!fs.existsSync(this.file)) {
      this.error = "Native MixSpan audio service missing from application resources";
      this.deferRestart();
      return false;
    }
    this.closed = false;
    this.buffer = "";
    this.child = spawn(this.file, ["--serve"], {stdio:["pipe","pipe","pipe"],windowsHide:true});
    const child = this.child;
    child.stdout.setEncoding("utf8");
    child.stdout.on("data",(chunk)=>{ if (this.child === child) this.onData(chunk); });
    child.stderr.on("data",(chunk)=>{
      const msg = String(chunk).trim();
      if (msg && process.env.MIXSPAN_DEBUG_HOST === "1") console.error("MixSpan native:",msg);
    });
    child.on("error",(error)=>this.fail(error.message,child));
    child.stdin.on("error",(error)=>this.fail(error.message,child));
    child.on("exit",(code)=>this.fail("Native audio host exited (" + code + ")",child));
    return true;
  }
  fail(reason, child = this.child) {
    if (child !== this.child) return;
    this.buffer = "";
    this.error = reason;
    if (child && !this.shuttingDown) this.deferRestart();
    this.invalidateDevices();
    this.closed = true;
    this.child = null;
    for (const request of this.pending.splice(0)) {
      clearTimeout(request.timer);
      request.reject(new Error(reason));
    }
    if (child && !child.killed && child.exitCode == null && child.signalCode == null) child.kill();
  }
  onData(chunk) {
    this.buffer += chunk;
    if (this.buffer.length > 1024*1024) {
      this.fail("Unexpected native response length");
      return;
    }
    let pos;
    while ((pos = this.buffer.indexOf("\n")) !== -1) {
      const line = this.buffer.slice(0,pos);
      this.buffer = this.buffer.slice(pos+1);
      const job = this.pending.shift();
      if (!job) continue;
      clearTimeout(job.timer);
      try {
        const body = JSON.parse(line);
        if (body.ok !== true) job.reject(new Error(body.error || "Native command rejected"));
        else job.resolve(body);
      } catch (error) {
        job.reject(error);
      }
    }
  }
  request(line) {
    if (this.closed || !this.child || !this.child.stdin.writable) {
      return Promise.reject(new Error(this.error));
    }
    if (typeof line !== "string" || line.length > 2048 || /[\r\n]/.test(line)) {
      return Promise.reject(new TypeError("Invalid native protocol request"));
    }
    if (this.pending.length >= MAX_PENDING) {
      return Promise.reject(new Error("Native audio host is busy"));
    }
    const child = this.child;
    return new Promise((resolve,reject)=>{
      const job = {resolve,reject,timer:null};
      job.timer = setTimeout(()=>{
        const index=this.pending.indexOf(job);
        if (index !== -1) {
          // If one request is lost, future ordered responses can't be safely matched.
          this.fail("Native host response timed out",child);
        }
      },REQUEST_TIMEOUT);
      this.pending.push(job);
      try {
        child.stdin.write(line+"\n",(error)=>{
          if(error)this.fail(error.message,child);
        });
      } catch (error) {
        this.fail(error.message,child);
      }
    });
  }
  async snapshot() {
    if (this.shuttingDown || (!this.child && !this.start())) throw new Error(this.error);
    // Avoid enumerating every physical and virtual audio driver on each
    // UI state refresh. Graph state remains fresh, device discovery is cached
    // for 15 seconds and may be manually invalidated on a device-change event.
    const revision = this.discoveryRevision;
    const stale = !this.cachedDiscovery || Date.now()-this.lastDiscovery>15000;
    const child = this.child;
    const ensureCurrent = () => {
      if (this.child !== child || !child) throw new Error("Native host changed during snapshot");
      if (this.discoveryRevision !== revision) throw new Error("Device discovery invalidated during snapshot");
    };
    const graph = await this.request("STATE");
    ensureCurrent();
    if (stale) {
      const [devices, streams] = await Promise.all([
        this.request("DEVICES"),
        this.request("STREAM_DEVICES")
      ]);
      ensureCurrent();
      this.cachedDiscovery = {devices:devices.devices,streams};
      this.lastDiscovery = Date.now();
    }
    this.retryDelay = 0;
    this.retryAt = 0;
    return {online:true,...this.cachedDiscovery,graph};
  }
  stop() {
    this.shuttingDown = true;
    this.fail("Audio host shutting down");
  }
}

module.exports = {NativeHost,nativeBinary,nativeCommand};
