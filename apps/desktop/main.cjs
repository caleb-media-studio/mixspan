"use strict";
const {app,BrowserWindow,ipcMain,shell,session}=require("electron");
const path=require("node:path");
const backend=require("./bridge.cjs");
const {NativeHost,nativeBinary,nativeCommand}=require("./native-host.cjs");
const {GraphStore}=require("./graph-store.cjs");
let nativeHost;
let graphStore;
let windowRef;
function createWindow() {
  windowRef=new BrowserWindow({
    width:1540,height:980,minWidth:1060,minHeight:710,backgroundColor:"#0d1016",
    title:"MixSpan",show:false,
    titleBarStyle:process.platform==="darwin"?"hiddenInset":"default",
    webPreferences:{preload:path.join(__dirname,"preload.cjs"),sandbox:true,
      contextIsolation:true,nodeIntegration:false,webSecurity:true,
      devTools:!app.isPackaged}
  });
  windowRef.once("ready-to-show",()=>windowRef?.show());
  windowRef.loadFile(path.join(__dirname,"src","index.html"));
  windowRef.webContents.setWindowOpenHandler(()=>({action:"deny"}));
  windowRef.webContents.on("will-navigate",(e)=>e.preventDefault());
}
app.whenReady().then(()=>{
  app.setAppUserModelId("com.calebmau.mixspan");
  session.defaultSession.webRequest.onBeforeRequest((details,callback)=>{
    callback({cancel:!details.url.startsWith("file://") && !details.url.startsWith("devtools://")});
  });
  ipcMain.handle("mixspan:state",async(event)=>{
    if(event.sender!==windowRef?.webContents) return {online:false,error:"Invalid window"};
    try{return {online:true,state:await backend.state()};}
    catch(error){return {online:false,error:error.message||"Backend offline"};}
  });
  ipcMain.handle("mixspan:command",async(event,payload)=>{
    if(event.sender!==windowRef?.webContents)throw new Error("Invalid window");
    return await backend.command(payload);
  });
  ipcMain.handle("mixspan:native-state",async(event)=>{
    if(event.sender!==windowRef?.webContents)return {online:false,error:"Invalid window"};
    if(!nativeHost)return {online:false,error:"Native host unavailable"};
    try{return await nativeHost.snapshot();}
    catch(error){return {online:false,error:error.message||"Native host offline"};}
  });
  ipcMain.handle("mixspan:refresh-devices",async(event)=>{
    if(event.sender!==windowRef?.webContents)throw new Error("Invalid window");
    if(!nativeHost)throw new Error("Native host unavailable");
    nativeHost.invalidateDevices();
    return await nativeHost.snapshot();
  });
  ipcMain.handle("mixspan:native-command",async(event,payload)=>{
    if(event.sender!==windowRef?.webContents)throw new Error("Invalid window");
    if(!nativeHost || !nativeHost.child)throw new Error("Native host unavailable");
    const result=await nativeHost.request(nativeCommand(payload));
    if(["send","sourceGain","sourceMute","busGain","busMute"].includes(payload?.type)){
      const graph=await nativeHost.request("STATE");
      graphStore.save(graph);
    }
    return result;
  });
  ipcMain.handle("mixspan:docs",async(event)=>{
    if(event.sender===windowRef?.webContents)
      await shell.openExternal("https://github.com/caleb-media-studio/mixspan");
  });
  nativeHost=new NativeHost(nativeBinary({
    packaged:app.isPackaged,resourcesPath:process.resourcesPath
  }));
  graphStore=new GraphStore(app.getPath("userData"));
  nativeHost.start();
  graphStore.restore(nativeHost).catch((error)=>{
    // The app remains usable if local settings are corrupt or not supported.
    console.error("MixSpan could not restore software graph settings:",error.message);
  });
  createWindow();
  app.on("activate",()=>{
    if(BrowserWindow.getAllWindows().length===0)createWindow();
  });
});
app.on("window-all-closed",()=>{if(process.platform!=="darwin")app.quit();});

app.on("before-quit",()=>nativeHost?.stop());
