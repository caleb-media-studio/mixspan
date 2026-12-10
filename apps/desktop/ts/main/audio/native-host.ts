import {spawn, type ChildProcessWithoutNullStreams} from "node:child_process";
import {existsSync} from "node:fs";
import path from "node:path";
import type {AudioEndpoint, MixGraph, NativeSnapshot, StreamInventory} from "../../contracts/audio";
export {nativeCommand} from "./commands";

const MAX_PENDING = 32;
const REQUEST_TIMEOUT_MS = 3500;
const MAX_RESPONSE_BYTES = 1024 * 1024;
const DISCOVERY_CACHE_MS = 15000;

type Pending = {resolve:(value:any)=>void;reject:(error:Error)=>void;timer:NodeJS.Timeout};
type Reply = {ok: boolean; error?: string; [key:string]:any};
type DiscoveryCache = {devices:AudioEndpoint[];streams:StreamInventory};

export function nativeBinary(options:{packaged?:boolean;resourcesPath?:string}={}) {
  const filename=process.platform==="win32"?"mixspan-audio-host.exe":"mixspan-audio-host";
  const root=options.packaged
    ? path.join(options.resourcesPath||process.resourcesPath||"","native-host","bin")
    : path.resolve(__dirname,"../../../../../build/native-host/stage/bin");
  // dist/main/audio -> repository build/ is five levels above
  return path.join(root,filename);
}

/** Owns C++ engine lifecycle and serializes JSON-line stdio replies. */
export class NativeHost {
  public child:ChildProcessWithoutNullStreams|null=null;
  public error="Native backend is not running";
  private closed=false;
  private buffer="";
  private pending:Pending[]=[];
  private cachedDiscovery:DiscoveryCache|null=null;
  private lastDiscovery=0;

  constructor(public readonly file:string){}

  invalidateDevices() {
    this.cachedDiscovery=null;
    this.lastDiscovery=0;
  }

  start():boolean {
    if(this.child)return true;
    if(!existsSync(this.file)){
      this.error="Native MixSpan audio service missing from application resources";
      return false;
    }
    this.closed=false;
    this.buffer="";
    this.error="";
    const child=spawn(this.file,["--serve"],{stdio:["pipe","pipe","pipe"],windowsHide:true});
    this.child=child;
    child.stdout.setEncoding("utf8");
    child.stdout.on("data",(chunk:string)=>{if(this.child===child)this.onData(chunk);});
    child.stderr.on("data",(chunk:Buffer)=>{
      if(process.env.MIXSPAN_DEBUG_HOST==="1"){
        const msg=String(chunk).trim();
        if(msg)console.error("MixSpan native:",msg);
      }
    });
    child.on("error",(err:Error)=>{if(this.child===child)this.fail(err.message);});
    child.on("exit",(code:number|null)=>{if(this.child===child)this.fail("Native audio host exited ("+code+")");});
    return true;
  }

  private fail(reason:string){
    this.error=reason;
    this.invalidateDevices();
    this.closed=true;
    this.child=null;
    this.buffer="";
    for(const job of this.pending.splice(0)){
      clearTimeout(job.timer);
      job.reject(new Error(reason));
    }
  }

  private onData(chunk:string){
    this.buffer+=chunk;
    if(this.buffer.length>MAX_RESPONSE_BYTES){
      const child=this.child;
      this.fail("Unexpected native response length");
      child?.kill();
      return;
    }
    let pos:number;
    while((pos=this.buffer.indexOf("\n"))!==-1){
      const line=this.buffer.slice(0,pos);
      this.buffer=this.buffer.slice(pos+1);
      const job=this.pending.shift();
      if(!job)continue;
      clearTimeout(job.timer);
      try{
        const reply=JSON.parse(line) as Reply;
        if(reply.ok!==true)job.reject(new Error(reply.error||"Native command rejected"));
        else job.resolve(reply);
      }catch(err){
        job.reject(err instanceof Error?err:new Error(String(err)));
      }
    }
  }

  request<T=Reply>(line:string):Promise<T>{
    if(this.closed||!this.child||!this.child.stdin.writable)
      return Promise.reject(new Error(this.error||"Native service unavailable"));
    if(typeof line!=="string"||line.length>2048||/[\r\n]/.test(line))
      return Promise.reject(new TypeError("Invalid native protocol request"));
    if(this.pending.length>=MAX_PENDING)
      return Promise.reject(new Error("Native audio host is busy"));
    const child=this.child;
    return new Promise<T>((resolve,reject)=>{
      const job:Pending={resolve:resolve as (value:any)=>void,reject,timer:null as unknown as NodeJS.Timeout};
      job.timer=setTimeout(()=>{
        if(this.pending.includes(job)){
          const child=this.child;
          this.fail("Native host response timed out");
          child?.kill();
        }
      },REQUEST_TIMEOUT_MS);
      this.pending.push(job);
      child.stdin.write(line+"\n",(err?:Error|null)=>{
        if(err&&this.child===child){
          this.fail(err.message);
          child.kill();
        }
      });
    });
  }

  async snapshot():Promise<NativeSnapshot>{
    const needsDiscovery=!this.cachedDiscovery||Date.now()-this.lastDiscovery>DISCOVERY_CACHE_MS;
    const graph=await this.request<MixGraph>("STATE");
    if(needsDiscovery){
      const [devices,streams]=await Promise.all([
        this.request<{devices:AudioEndpoint[]}>("DEVICES"),
        this.request<StreamInventory>("STREAM_DEVICES")
      ]);
      this.cachedDiscovery={devices:devices.devices,streams};
      this.lastDiscovery=Date.now();
    }
    return {online:true,...this.cachedDiscovery!,graph};
  }

  stop(){
    const child=this.child;
    this.fail("Audio host shutting down");
    if(child&&!child.killed)child.kill();
  }
}
