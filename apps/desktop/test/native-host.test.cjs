const {test}=require("node:test");
const assert=require("node:assert/strict");
const {NativeHost,nativeCommand,nativeBinary}=require("../native-host.cjs");

test("native routes are strictly mapped to expected graph source and bus",()=>{
  assert.equal(nativeCommand({type:"send",source:"Game",bus:"Broadcast",value:0.25}),
    "SEND Game Broadcast 0.25");
  assert.equal(nativeCommand({type:"sourceMute",source:"Mic",value:1}),
    "SOURCE_MUTE Mic - 1");
  assert.equal(nativeCommand({type:"busGain",bus:"Monitor",value:0.7}),
    "BUS_GAIN - Monitor 0.7");
});
test("native commands reject arbitrary process paths and malformed parameters",()=>{
  assert.throws(()=>nativeCommand({type:"exec",source:"Game",bus:"Monitor",value:0}),TypeError);
  assert.throws(()=>nativeCommand({type:"send",source:"Game; rm -rf /",bus:"Monitor",value:1}),TypeError);
  assert.throws(()=>nativeCommand({type:"send",source:"Game",bus:"NotAnOutput",value:1}),TypeError);
  assert.throws(()=>nativeCommand({type:"send",source:"Game",bus:"Monitor",value:NaN}),RangeError);
});
test("native executable location is fixed and platform-specific",()=>{
  assert.match(nativeBinary({packaged:false}),/mixspan-audio-host(?:\.exe)?$/);
  assert.match(nativeBinary({packaged:true,resourcesPath:"/tmp/resource"}),
    /native-host[/\\]bin[/\\]mixspan-audio-host(?:\.exe)?$/);
});

test("physical monitoring requires explicit valid device and channel choice",()=>{
  assert.equal(nativeCommand({type:"monitorStart",captureIndex:1,playbackIndex:3,inputChannel:1}),
    "MONITOR_START 1 3 1");
  assert.equal(nativeCommand({type:"monitorStop"}),"MONITOR_STOP");
  assert.throws(()=>nativeCommand({type:"monitorStart",captureIndex:-1,playbackIndex:3,inputChannel:1}),RangeError);
  assert.throws(()=>nativeCommand({type:"monitorStart",captureIndex:"1",playbackIndex:3,inputChannel:1}),RangeError);
});

test("native graph remains fresh without repeated driver scans",async()=>{
  const host=new NativeHost("/nonexistent");
  // Mock a stable subprocess identity; request() is stubbed below.
  host.child={};
  const called=[];
  host.request=async (line)=>{
    called.push(line);
    if(line==="STATE")return {sources:[],buses:[],sends:[]};
    if(line==="DEVICES")return {devices:[{name:"A test endpoint"}]};
    if(line==="STREAM_DEVICES")return {capture:[],playback:[]};
    throw new Error("Unsupported test line");
  };
  const first=await host.snapshot();
  const second=await host.snapshot();
  assert.equal(first.devices[0].name,"A test endpoint");
  assert.equal(second.graph.sources.length,0);
  assert.deepEqual(called,["STATE","DEVICES","STREAM_DEVICES","STATE"]);
  host.invalidateDevices();
  await host.snapshot();
  assert.equal(called.filter((x)=>x==="DEVICES").length,2);
  assert.equal(called.filter((x)=>x==="STATE").length,3);
});
