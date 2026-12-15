"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const {NativeHost} = require("../native-host.cjs");

function fixture() {
  const host = new NativeHost("unused");
  host.child = {};
  const calls = [];
  host.request = line => new Promise((resolve,reject) => calls.push({line,resolve,reject}));
  return {host,calls};
}

test("invalidation during graph request prevents obsolete discovery", async () => {
  const {host,calls} = fixture();
  const pending = host.snapshot();
  host.invalidateDevices();
  calls[0].resolve({ok:true});
  await assert.rejects(pending,/invalidated/);
  assert.equal(calls.length,1);
  assert.equal(host.cachedDiscovery,null);
});

test("obsolete discovery cannot overwrite a newer snapshot", async () => {
  const {host,calls} = fixture();
  const old = host.snapshot();
  calls[0].resolve({ok:true});
  await Promise.resolve();
  assert.deepEqual(calls.map(c=>c.line),["STATE","DEVICES","STREAM_DEVICES"]);
  host.invalidateDevices();
  const fresh = host.snapshot();
  calls[3].resolve({ok:true});
  await Promise.resolve();
  calls[4].resolve({devices:["new"]});
  calls[5].resolve({ok:true});
  assert.deepEqual((await fresh).devices,["new"]);
  calls[1].resolve({devices:["old"]});
  calls[2].resolve({ok:true});
  await assert.rejects(old,/invalidated/);
  assert.deepEqual(host.cachedDiscovery.devices,["new"]);
});

test("replacement subprocess cannot publish old discovery", async () => {
  const {host,calls} = fixture();
  const pending = host.snapshot();
  calls[0].resolve({ok:true});
  await Promise.resolve();
  host.child = {};
  calls[1].resolve({devices:["old"]});
  calls[2].resolve({ok:true});
  await assert.rejects(pending,/host changed/);
  assert.equal(host.cachedDiscovery,null);
});

test("read-only snapshot recovers failed host without replaying controls", async () => {
  const host = new NativeHost("unused");
  const calls = [];
  let starts = 0;
  host.start = () => {
    starts++;
    host.child = {kill() {}};
    host.closed = false;
    return true;
  };
  host.request = async line => {
    calls.push(line);
    return {ok:true,devices:[starts]};
  };
  assert.deepEqual((await host.snapshot()).devices,[1]);
  host.fail("synthetic exit");
  assert.deepEqual((await host.snapshot()).devices,[2]);
  assert.equal(starts,2);
  assert.deepEqual(calls,["STATE","DEVICES","STREAM_DEVICES","STATE","DEVICES","STREAM_DEVICES"]);
  host.stop();
  await assert.rejects(host.snapshot(),/shutting down/);
  assert.equal(starts,2);
});

test("missing executable does not permit snapshot or control requests", async () => {
  const host = new NativeHost("/nonexistent/mixspan-test-host");
  await assert.rejects(host.snapshot(),/missing/);
  await assert.rejects(host.request("MONITOR_START 0 0 0"),/missing/);
  assert.equal(host.child,null);
  host.stop();
  assert.equal(host.start(),false);
});

test("missing executable retries use capped monotonic backoff", async () => {
  let now = 0;
  const host = new NativeHost("/nonexistent/mixspan-test-host", {now: () => now});
  for (const delay of [1000,2000,4000,8000,16000,30000,30000]) {
    await assert.rejects(host.snapshot(), /missing/);
    assert.equal(host.retryDelay, delay);
    const deadline = now + delay;
    assert.equal(host.retryAt, deadline);
    now = deadline - 1;
    await assert.rejects(host.snapshot(), /missing/);
    assert.equal(host.retryAt, deadline);
    now = deadline;
  }
});

test("successful snapshot resets failure backoff; retired child does not extend it", async () => {
  let now = 0;
  const host = new NativeHost("unused", {now: () => now});
  const retired = {kill() {}};
  host.child = retired;
  host.fail("exit", retired);
  assert.equal(host.retryAt, 1000);
  now = 1000;
  host.child = {kill() {}};
  host.fail("late exit", retired);
  assert.equal(host.retryAt, 1000);
  host.request = async () => ({ok:true,devices:[]});
  await host.snapshot();
  assert.equal(host.retryDelay, 0);
  host.fail("new exit");
  assert.equal(host.retryAt, 2000);
  host.stop();
  assert.equal(host.retryAt, 2000);
});
