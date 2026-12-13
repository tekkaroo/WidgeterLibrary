// Runs the Widgeter APP's Bluetooth code (WdgrSession, runProvision, Wdgr2Client) against the real device engine
// (the same C++ session engine that runs on the ESP32, driven through ./sim). Built and run by app_test.sh.
import { randomBytes } from 'crypto';
import { spawn } from 'child_process';
import readline from 'readline';
import Wdgr2Client from 'APP/utils/wdgr/Wdgr2Client';
import WdgrSession, { WdgrError, mayReconnect } from 'APP/utils/wdgr/WdgrSession';
import { runProvision, ProvisionError } from 'APP/utils/wdgr/provisionCore';
import WdgrManager from 'APP/utils/wdgr/WdgrManager';
import { enableCloudOnUnits, disableCloudOnUnits } from 'APP/utils/wdgr/kitCloud';

const KEY = '0102030405060708090a0b0c0d0e0f10', NEW = 'a0'.repeat(16);
const sim = spawn('./sim', [], { cwd: process.env.HOST_TEST_DIR });
let client = null, sline = [];
sim.stderr.on('data', (d) => { process.stderr.write(d); process.exitCode = 1; });
readline.createInterface({ input: sim.stdout }).on('line', (l) => {
  const p = l.split(' ');
  if (p[0] === 'O') client.onChunk(Uint8Array.from(Buffer.from(p[2], 'hex')));
  else if (p[0] === 'D' || p[0] === 'S') { const w = sline.shift(); if (w) w(l); }
});
const cmd = (c, wait) => { sim.stdin.write(c + '\n'); return wait ? new Promise((r) => sline.push(r)) : undefined; };
const rnd = (n) => Uint8Array.from(randomBytes(n));
const tick = (ms) => new Promise((r) => setTimeout(r, ms));
let pass = 0, fail = 0;
const ok = (c, name) => { if (process.env.V) console.log(c ? 'ok  ' : 'FAIL', name); c ? pass++ : (fail++, console.log('FAIL', name)); };

// The transport the app would use, but wired to the simulator. After a config request the simulated device
// needs a nudge ("P") to run its connection test.
const makeClient = (key) => new Wdgr2Client(key, (b) => cmd(`C 0 ${Buffer.from(b).toString('hex')}`), rnd, 40);
const openLinkFor = async (key) => {
  cmd('R 0');
  client = makeClient(key);
  const orig = client.request.bind(client);
  client.request = async (inner, t) => { const r = await orig(inner, t); if (inner.op === 'config' && r.op === 'config_ok') setTimeout(() => cmd('P'), 0); return r; };
  return { client, close: async () => { cmd('R 0'); } };
};
const msgs = [];
const unit = (o) => Object.assign({ device_id: 'ABCDEFGHJK', unit_key: KEY, new_unit_key: NEW, mqtt_password: 'secretpw' }, o);
const attempt = async (args) => { try { return await runProvision(Object.assign({ openLinkFor, onStatus: (t) => msgs.push(t), broker: null }, args)); } catch (e) { return e; } };

(async () => {
  // ---- local-only claim ----
  cmd('ST unclaimed 0 0 0'); cmd('R 0');
  let r = await attempt({ unit: unit({ mqtt_password: undefined }), cloud: false });
  ok(!(r instanceof Error) && r.state === 'local' && r.alreadyDone === false, 'local-only claim ' + (r.message || JSON.stringify(r)));
  let q = await cmd('Q', true);
  ok(q.includes('local=1 st=local') && q.includes('staged=0 key=a0'), 'device is local with the new key: ' + q);

  // ---- retry after the device committed but the app never confirmed: old key refused, new key accepted ----
  r = await attempt({ unit: unit(), cloud: false });
  ok(!(r instanceof Error) && r.alreadyDone === true && r.state === 'local', 'interrupted claim, local: nothing to redo ' + (r.message || ''));

  // ---- ... but the owner now wants the cloud: continues with the cloud settings, no second rekey ----
  r = await attempt({ unit: unit(), cloud: true, wifi: { ssid: 'good', password: 'pw123456' } });
  ok(!(r instanceof Error) && r.state === 'cloud' && r.alreadyDone === false, 'local device then cloud ' + (r.message || JSON.stringify(r)));
  q = await cmd('Q', true); ok(q.includes('ssid=good') && q.includes('key=a0'), 'cloud settings saved, key unchanged: ' + q);

  // ---- cloud claim from unclaimed: rekey, config, test, commit ----
  cmd('ST unclaimed 0 0 0'); cmd('K ' + KEY); cmd('R 0'); msgs.length = 0;
  r = await attempt({ unit: unit(), cloud: true, wifi: { ssid: 'good', password: 'pw123456' } });
  ok(!(r instanceof Error) && r.state === 'cloud', 'cloud claim ' + (r.message || JSON.stringify(r)));
  ok(msgs.some((m) => /Securing/.test(m)) && msgs.some((m) => /WiFi/.test(m)) && msgs.some((m) => /Widgeter/.test(m)), 'progress reported: ' + msgs.join(' | '));
  q = await cmd('Q', true); ok(q.includes('committed=2') && q.includes('key=a0'), 'committed with the new key: ' + q);

  // ---- failures read as the owner needs ----
  const reset = (state, key) => { cmd(`ST ${state}`); cmd(`K ${key}`); cmd('R 0'); };
  reset('unclaimed 0 0 0', KEY);
  r = await attempt({ unit: unit({ unit_key: 'ff'.repeat(16), new_unit_key: 'ee'.repeat(16) }), cloud: false });
  ok(r instanceof ProvisionError && r.code === 'auth_failed', 'both keys wrong -> auth_failed ' + (r.code || r));
  cmd('T 61000');
  reset('cloud 0 1 1', NEW);   // the device holds the key the server is changing to: an earlier claim committed
  r = await attempt({ unit: unit({ unit_key: KEY, new_unit_key: NEW }), cloud: false });
  ok(!(r instanceof Error) && r.alreadyDone === true && r.state === 'cloud', 'earlier claim committed (cloud device), local wanted: left as is ' + (r.message || ''));
  reset('cloud 0 1 1', KEY);   // an owned device that still has the key we think it has: not ours to claim
  r = await attempt({ unit: unit({ unit_key: KEY, new_unit_key: NEW }), cloud: false });
  ok(r instanceof ProvisionError && r.code === 'not_allowed', 'owned device on the old key is refused ' + (r.code || JSON.stringify(r)));
  reset('unclaimed 0 0 0', KEY);
  r = await attempt({ unit: unit({ new_unit_key: undefined }), cloud: false });
  ok(r instanceof ProvisionError && r.code === 'no_key', 'missing new key -> no_key ' + (r.code || ''));
  r = await attempt({ unit: unit(), cloud: true, wifi: null });
  ok(r instanceof ProvisionError && r.code === 'no_wifi', 'cloud without wifi -> no_wifi');
  r = await attempt({ unit: unit(), cloud: true, wifi: { ssid: 'nowifi', password: 'x' } });
  ok(r instanceof ProvisionError && r.code === 'wifi_not_found' && r.wifiProblem === true, 'wrong wifi -> wifiProblem ' + (r.code || JSON.stringify(r)));
  q = await cmd('Q', true); ok(q.includes('committed=2') && q.includes('st=unclaimed') && q.includes('key=01'), 'a failed claim changes nothing on the device: ' + q);

  // ---- WdgrSession ----
  reset('cloud 0 1 1', KEY);
  client = makeClient(KEY);
  const events = []; const s = new WdgrSession(client, { now: () => nowMs });
  var nowMs = 1000;
  const ch = await s.open();
  ok(ch.state === 'cloud' && ch.local === true, 'session open');
  s.on('value', (v) => events.push(['value', v.slot, v.value])); s.on('status', (v) => events.push(['status', v.state, v.online])); s.on('close', (why) => events.push(['close', why]));
  ok((await s.status()).state === 'cloud', 'status()');
  await s.setWidget('relay', 1); ok((await s.getWidget('relay')) === '1', 'set then get as text');
  await s.setWidget('dimmer', 40);
  const st = await s.state(); ok(st.relay === '1' && st.dimmer === '40', 'state() ' + JSON.stringify(st));
  ok(s.values.dimmer === '40', 'last values cached on the session');
  await s.subscribe();
  events.length = 0;
  cmd('M 1 relay 0'); await tick(50); ok(events.some((e) => e[0] === 'value' && e[1] === 'relay' && e[2] === '0'), 'value push delivered');
  cmd('US 0'); await tick(50); ok(events.some((e) => e[0] === 'status' && e[1] === 'cloud' && e[2] === true), 'status push delivered');
  // a push for another slot right before a get must not be taken for the reply
  events.length = 0; cmd('M 1 dimmer 77'); const gv = await s.getWidget('relay');
  await tick(30); ok(gv === '0', 'widget_get reply not confused by a push ' + gv); ok(s.values.dimmer === '77', 'the pushed slot was still recorded');
  // errors become WdgrError with the device's code
  let err = null; try { await s.setWidget('nope', 1); } catch (e) { err = e; }
  ok(err instanceof WdgrError && err.code === 'unknown_slot', 'device refusal -> WdgrError ' + (err && err.code));
  err = null; try { await s.cloudOn(); await s.cloudOff(); await s.cloudOff(); } catch (e) { err = e; }
  ok(err === null || err.code === 'no_credentials', 'cloud_on/off calls pass through ' + (err && err.code));
  // requests are serialized: many at once come back in order
  const many = await Promise.all([s.getWidget('relay'), s.getWidget('dimmer'), s.getWidget('relay')]); ok(many.join() === '0,77,0', 'concurrent requests answered in order ' + many);
  // displaced: the session ends, requests fail with the reason, the manager is told not to reconnect for 60 s
  cmd('T 500000'); cmd('A 0'); cmd('T 540000'); events.length = 0; nowMs = 5000;
  cmd('Y 0'); await tick(80);
  ok(s.closed && s.closeReason === 'displaced' && events.some((e) => e[0] === 'close' && e[1] === 'displaced'), 'displaced ends the session');
  ok(!mayReconnect(s, 5000 + 59000) && mayReconnect(s, 5000 + 60000), 'no reconnect for 60 s after displaced');
  err = null; try { await s.ping(); } catch (e) { err = e; } ok(err && /displaced|closed/.test(err.code), 'requests on an ended session fail: ' + (err && err.code));
  ok(mayReconnect(null) && mayReconnect({ displacedAt: null }), 'a normal loss may reconnect at once');

  // ---- WdgrManager: automatic and on-request connections ----
  const waitFor = async (fn, ms = 2500) => { const t0 = Date.now(); while (Date.now() - t0 < ms) { if (await fn()) return true; await tick(15); } return false; };
  let lostFn = null, scans = 0, scanCount = () => scans;
  const transport = {
    scan(cb) { scans++; const iv = setInterval(() => cb({ id: 'x', name: 'WDGR-1' }), 25); return () => { clearInterval(iv); scans--; }; },
    async open(found, key) { cmd('R 0'); client = makeClient(key); const orq = client.request.bind(client); client.request = async (inner, t) => { const r = await orq(inner, t); if (inner.op === 'config' && r.op === 'config_ok') setTimeout(() => cmd('P'), 0); return r; }; return { client, close: async () => { cmd('R 0'); }, onLost: (fn) => { lostFn = fn; } }; },
  };
  reset('cloud 0 1 1', KEY); nowMs = 10000;
  const mgr = new WdgrManager({ transport, getKey: async () => KEY, now: () => nowMs, pingMs: 40 });
  const mev = []; mgr.on('state', (e) => mev.push(['state', e.state, e.reason])); mgr.on('error', (e) => mev.push(['error', e.error && (e.error.code || e.error.message)]));
  mgr.on('value', (e) => mev.push(['value', e.slot, e.value]));
  mgr.add({ id: 'dev1', bleName: 'WDGR-1', mode: 'automatic' });
  ok(scanCount() === 0, 'no scanning before start()');
  mgr.start();
  ok(await waitFor(() => mgr.isConnected('dev1')), 'automatic device connects when seen ' + JSON.stringify(mev));
  ok(mgr.values('dev1').relay !== undefined && mgr.statusOf('dev1') && mgr.statusOf('dev1').state === 'cloud', 'values and status loaded on connect');
  ok(await waitFor(() => scanCount() === 0), 'scanning stops once everything is connected');
  let w = await mgr.writeWidget('dev1', 'relay', 1); ok(w.ok === true && (await cmd('Q', true)).includes('relay=1'), 'write goes over Bluetooth');
  w = await mgr.writeWidget('dev1', 'nope', 1); ok(w.ok === false && w.reason === 'unknown_slot', 'invalid value reported, not sent to the server ' + JSON.stringify(w));
  w = await mgr.writeWidget('other', 'relay', 1); ok(w.ok === false && w.reason === 'not_connected', 'unknown device: use the server');
  cmd('M 1 relay 0'); ok(await waitFor(() => mgr.values('dev1').relay === '0'), 'push updates the stored value');
  await tick(150); ok(mgr.isConnected('dev1'), 'keepalive pings keep it connected');

  // values for the screens: live values win over the server's copy, only for connected devices and known slots
  const ctl = [{ control_name: 'relay', value: 'stale', device_id: 'dev1' }, { control_name: 'unknown', value: 'k', device_id: 'dev1' }, { control_name: 'relay', value: 'srv', device_id: 'other' }];
  ok(mgr.overlay(ctl) === true && ctl[0].value === mgr.values('dev1').relay && ctl[1].value === 'k' && ctl[2].value === 'srv', 'overlay: live value wins, others untouched');
  ok(mgr.overlay(ctl) === false, 'overlay: nothing to change the second time');
  const ctl2 = [{ control_name: 'relay', value: 'stale' }]; ok(mgr.overlay(ctl2, 'dev1') === true && ctl2[0].value === mgr.values('dev1').relay, 'overlay: device id can be passed in');

  // a lost link is retried when the device is seen again
  mev.length = 0; lostFn(); ok(mgr.state('dev1') === 'idle', 'lost link -> idle');
  ok(await waitFor(() => mgr.isConnected('dev1')), 'reconnects after a lost link ' + JSON.stringify(mev));
  w = await mgr.writeWidget('dev1', 'relay', 0); ok(w.ok === true, 'works again after reconnecting');

  // displaced: no automatic reconnect for 60 s
  cmd('T 500000'); cmd('A 0'); cmd('T 540000'); nowMs = 20000; mev.length = 0; cmd('Y 0');
  ok(await waitFor(() => mgr.state('dev1') === 'idle'), 'displaced -> idle');
  await tick(200); ok(mgr.state('dev1') === 'idle', 'does not fight for the slot during the cooldown');
  w = await mgr.writeWidget('dev1', 'relay', 1); ok(w.ok === false && w.reason === 'not_connected', 'writes fall back to the server meanwhile');
  nowMs = 20000 + 61000; ok(await waitFor(() => mgr.isConnected('dev1')), 'reconnects after the cooldown');
  // ... but a deliberate request overrides it
  cmd('T 600000'); cmd('A 0'); cmd('T 640000'); nowMs = 90000; cmd('Y 0'); ok(await waitFor(() => mgr.state('dev1') === 'idle'), 'displaced again');
  await mgr.connectNow('dev1'); ok(mgr.isConnected('dev1'), 'connectNow overrides the cooldown');

  // on request: only connects when asked, and stays off after disconnect()
  mgr.setMode('dev1', 'on_request'); await mgr.disconnect('dev1'); ok(mgr.state('dev1') === 'idle', 'disconnect()');
  await tick(200); ok(mgr.state('dev1') === 'idle' && scanCount() === 0, 'on request: no scanning, no connection on its own');
  await mgr.connectNow('dev1'); ok(mgr.isConnected('dev1'), 'on request: connectNow connects');
  await mgr.disconnect('dev1'); mgr.setMode('dev1', 'automatic'); ok(await waitFor(() => mgr.isConnected('dev1')), 'back to automatic reconnects');

  // stop() when the app leaves the foreground
  await mgr.stop(); ok(mgr.state('dev1') === 'idle' && scanCount() === 0, 'stop(): sessions closed, scanning stopped');
  await tick(100); ok(mgr.state('dev1') === 'idle', 'nothing reconnects while stopped');
  mgr.start(); ok(await waitFor(() => mgr.isConnected('dev1')), 'start() resumes');
  await mgr.stop();

  // a device with no key on this phone is not retried in a loop, and recovers when the key arrives
  let haveKey = false; const mgr2 = new WdgrManager({ transport, getKey: async () => (haveKey ? KEY : null), now: () => nowMs, pingMs: 0 });
  const e2 = []; mgr2.on('error', (e) => e2.push(e.error && e.error.code));
  mgr2.add({ id: 'dev1', bleName: 'WDGR-1', mode: 'automatic' }); mgr2.start();
  ok(await waitFor(() => e2.length >= 1), 'no key -> error'); await tick(200); ok(e2.length === 1 && e2[0] === 'no_key' && scanCount() === 0, 'no key: one error, not a loop ' + e2.join());
  haveKey = true; mgr2.keyChanged('dev1'); ok(await waitFor(() => mgr2.isConnected('dev1')), 'connects once the key is available');
  // on-request connect times out when the device is not there
  await mgr2.remove('dev1'); mgr2.add({ id: 'ghost', bleName: 'WDGR-NOPE', mode: 'on_request' });
  let te = null; try { await mgr2.connectNow('ghost', 150); } catch (e) { te = e; } ok(te && te.code === 'not_found', 'connectNow times out with not_found');
  await mgr2.stop();

  // ---- turning the cloud on and off for a unit over Bluetooth (kitCloud) ----
  const mgr3 = new WdgrManager({ transport, getKey: async () => KEY, now: () => nowMs, pingMs: 20 });
  mgr3.add({ id: 'dev1', bleName: 'WDGR-1', mode: 'on_request' });
  // a committed device restarts, which ends the link: do the same here
  const drop = async () => { if (lostFn) lostFn(); await waitFor(() => mgr3.state('dev1') === 'idle'); };
  const unitInfo = [{ device_id: 'dev1', mqtt_password: 'secretpw' }];
  const said = [];
  reset('local 0 0 1', KEY); cmd('W -');
  let res = await enableCloudOnUnits({ manager: mgr3, units: unitInfo, wifi: null, broker: null, onStatus: (id, t) => said.push(t) });
  ok(res[0].ok === false && res[0].needsWifi === true, 'no saved WiFi and none given -> needsWifi ' + JSON.stringify(res));
  q = await cmd('Q', true); ok(q.includes('ssid= '), 'nothing was sent to the device: ' + q);
  res = await enableCloudOnUnits({ manager: mgr3, units: unitInfo, wifi: { ssid: 'nowifi', password: 'x' }, broker: null, onStatus: () => {} });
  ok(res[0].ok === false && res[0].wifiProblem === true, 'wrong network is reported as a WiFi problem ' + JSON.stringify(res));
  const before = (await cmd('Q', true)).match(/committed=(\d+)/)[1];
  res = await enableCloudOnUnits({ manager: mgr3, units: unitInfo, wifi: { ssid: 'good', password: 'pw123456' }, broker: null, onStatus: (id, t) => said.push(t) });
  q = await cmd('Q', true);
  ok(res[0].ok === true && !res[0].skipped && q.includes('ssid=good') && Number(q.match(/committed=(\d+)/)[1]) === Number(before) + 1, 'cloud turned on with WiFi given, while keepalive pings run ' + JSON.stringify(res) + q);
  ok(said.some((t) => /WiFi/.test(t)) && said.some((t) => /Finishing/.test(t)), 'progress reported');
  await drop(); reset('local 0 0 1', KEY); cmd('W good');
  const before2 = (await cmd('Q', true)).match(/committed=(\d+)/)[1];
  res = await enableCloudOnUnits({ manager: mgr3, units: unitInfo, wifi: null, broker: null, onStatus: () => {} });
  q = await cmd('Q', true);
  ok(res[0].ok === true && Number(q.match(/committed=(\d+)/)[1]) === Number(before2) + 1, 'saved WiFi is reused when none is given ' + JSON.stringify(res));
  await drop(); reset('cloud 0 1 1', KEY); cmd('W good');
  const before3 = (await cmd('Q', true)).match(/committed=(\d+)/)[1];
  res = await enableCloudOnUnits({ manager: mgr3, units: unitInfo, wifi: null, broker: null, onStatus: () => {} });
  ok(res[0].ok === true && res[0].skipped === true && (await cmd('Q', true)).includes('committed=' + before3), 'already on the cloud and online: left alone');
  const offs = Number((await cmd('Q', true)).match(/off=(\d+)/)[1]);
  const doneIds = await disableCloudOnUnits({ manager: mgr3, deviceIds: ['dev1', 'not-connected'] });
  ok(doneIds.join() === 'dev1' && Number((await cmd('Q', true)).match(/off=(\d+)/)[1]) === offs + 1, 'cloud_off over Bluetooth for connected units only');
  await mgr3.stop();

  console.log(`${pass} passed, ${fail} failed`); sim.kill(); process.exit(fail ? 1 : 0);
})().catch((e) => { console.log('ERR', e); sim.kill(); process.exit(1); });
