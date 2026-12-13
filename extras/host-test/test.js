'use strict';
const { spawn } = require('child_process'); const readline = require('readline');
const { Wdgr2Client } = require('../reference-client/wdgr2.js');
const KEY = '0102030405060708090a0b0c0d0e0f10';
const sim = spawn('./sim', [], { cwd: __dirname }); const clients = [null, null]; let sline = [];
sim.stderr.on('data', d => { process.stderr.write(d); process.exitCode = 1; });
readline.createInterface({ input: sim.stdout }).on('line', l => {
  const p = l.split(' ');
  if (p[0] === 'O') clients[+p[1]].onChunk(Buffer.from(p[2], 'hex'));
  else if (p[0] === 'D' || p[0] === 'S') { const w = sline.shift(); if (w) w(l); }
});
const cmd = (c, wait) => { sim.stdin.write(c + '\n'); return wait ? new Promise(r => sline.push(r)) : undefined; };
const mk = (i, key = KEY, chunk = 40) => (clients[i] = new Wdgr2Client(key, b => cmd(`C ${i} ${b.toString('hex')}`), chunk));
let pass = 0, fail = 0;
const ok = (c, name) => { if (process.env.V) console.log(c ? 'ok  ' : 'FAIL', name); c ? pass++ : (fail++, console.log('FAIL', name)); };
const tick = ms => new Promise(r => setTimeout(r, ms));
(async () => {
  // known-answer for the crypto, so other implementations can check themselves
  const crypto = require('crypto');
  ok(crypto.createHmac('sha256', Buffer.alloc(0)).update('').digest('hex') === 'b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad', 'hmac kat');

  let a = mk(0), b2; const ch = await a.connect();
  ok(ch.device_id === 'ABCDEFGHJK' && ch.state === 'unclaimed' && ch.config && ch.local && ch.recovery === false && ch.power === 'mains', 'challenge fields');
  ok((await a.request({ op: 'ping' })).op === 'pong', 'ping');

  // config: bad wifi first, then correct, then commit
  let r = await a.request({ op: 'config', wifi: { ssid: 'nowifi', pass: 'x' } }); ok(r.op === 'config_ok', 'config_ok');
  cmd('P', true); ok((await a.next()).step === 'wifi', 'progress wifi');
  r = await a.next(); ok(r.op === 'test_failed' && r.code === 'wifi_not_found', 'test_failed ' + JSON.stringify(r));
  ok((await a.request({ op: 'commit' })).code === 'bad_state', 'commit before test refused');
  r = await a.request({ op: 'config', wifi: { ssid: 'good', pass: 'pw123456' }, mqtt: { password: 'secretpw' } }); ok(r.op === 'config_ok', 'config 2');
  await cmd('P', true);
  const steps = []; for (let i = 0; i < 4; i++) steps.push((await a.next())); 
  ok(steps.map(s => s.step || s.op).join() === 'wifi,time,mqtt,test_ok', 'progress sequence ' + steps.map(s => s.step || s.op));
  r = await a.request({ op: 'commit' }); ok(r.op === 'commit_ok', 'commit_ok');
  ok((await cmd('Q', true)).includes('committed=1 relay=0 ssid=good'), 'committed state');
  // short mqtt password refused synchronously
  cmd('R 0'); a = mk(0); await a.connect();
  r = await a.request({ op: 'config', mqtt: { password: 'ab' } }); ok(r.op === 'config_ok', 'config accepted'); r = await a.next(); ok(r.code === 'invalid_config', 'short password refused');
  r = await a.request({ op: 'config' }); ok(r.code === 'invalid_config', 'empty config refused');
  r = await a.request({ op: 'nope' }); ok(r.code === 'unknown_op', 'unknown op');

  // replay protection: resend an old envelope
  cmd('R 0'); a = mk(0); await a.connect(); await a.request({ op: 'ping' });
  const saved = []; const origSend = a.send; a.send = b => { saved.push(b); origSend(b); };
  await a.request({ op: 'ping' }); const replay = saved.slice(); a.send = origSend;
  replay.forEach(b => origSend(b)); const rr = await a.next(); ok(rr.code === 'bad_counter', 'replay rejected');

  // tampering: flip a tag byte
  a.counter++; const c = a.counter; const ct = a._xor(0, c, Buffer.from('{"op":"ping"}'));
  a._sendJson({ op: 's', c, ct: ct.toString('hex'), tag: '00'.repeat(32) }); ok((await a.next()).code === 'bad_tag', 'bad tag rejected');

  // local control with two sessions + subscribe
  cmd('MODE 0 1'); cmd('R 0'); a = mk(0); const b = mk(1); await a.connect(); await b.connect();
  ok((await a.request({ op: 'config', mqtt: { password: 'secretpw' } })).code === 'not_allowed', 'server settings blocked when running');
  ok((await a.request({ op: 'widget_set', slot: 'relay', value: '1' })).op === 'ok', 'widget_set');
  ok((await b.request({ op: 'widget_get', slot: 'relay' })).value === '1', 'widget_get on other session');
  ok((await b.request({ op: 'widget_set', slot: 'nope', value: '1' })).code === 'unknown_slot', 'unknown slot');
  ok((await b.request({ op: 'widget_set', slot: 'dimmer', value: 77 })).op === 'ok', 'numeric value');
  const st = await a.request({ op: 'state' }); ok(st.widgets.relay === '1' && st.widgets.dimmer === '77', 'state ' + JSON.stringify(st));
  ok((await b.request({ op: 'subscribe' })).op === 'ok', 'subscribe');
  cmd('M 0 relay 0'); ok((await b.next()).value === '0', 'pushed value');
  cmd('MODE 0 0'); ok((await a.request({ op: 'widget_get', slot: 'relay' })).code === 'not_allowed', 'local disabled');
  cmd('MODE 0 1');

  // wrong key: lockout after 5 failures shared across sessions
  cmd('R 0'); cmd('R 1'); let fails = 0;
  for (let i = 0; i < 5; i++) { const w = mk(i % 2, 'ff'.repeat(16)); w.attack = true; try { await w.connect(); } catch (e) { if (/mismatch|auth_failed/.test(e.message)) fails++; } cmd(`R ${i % 2}`); }
  ok(fails === 5, 'five failed auths ' + fails);
  const lk = mk(0); try { await lk.connect(); ok(false, 'locked'); } catch (e) { ok(e.message === 'locked' || e.msg && e.msg.code === 'locked', 'locked out ' + e.message); }
  cmd('T 61000'); cmd('R 0'); ok((await mk(0).connect()).op === 'challenge', 'unlock after 60s');
  // ================= local / cloud modes (PROTOCOL.md, "Device model") =================
  // 1. challenge reflects the state
  cmd('ST unclaimed 0 0 0'); cmd('R 0'); cmd('R 1');
  a = mk(0); let c1 = await a.connect();
  ok(c1.state === 'unclaimed' && c1.config === true && c1.local === false, 'unclaimed: config yes, local no');
  ok((await a.request({ op: 'status' })).code === 'not_allowed', 'status needs local');
  ok((await a.request({ op: 'cloud_off' })).code === 'not_allowed', 'cloud_off needs local');

  // 2. claim without the cloud: needs a key change first
  r = await a.request({ op: 'commit', local: true }); ok(r.code === 'rekey_required', 'local commit needs rekey ' + JSON.stringify(r));
  ok((await a.request({ op: 'rekey', key: 'abcd' })).code === 'invalid_config', 'short key refused');
  ok((await a.request({ op: 'rekey', key: 'zz'.repeat(16) })).code === 'invalid_config', 'non-hex key refused');
  const NEWKEY = 'a0'.repeat(16);
  ok((await a.request({ op: 'rekey', key: NEWKEY })).op === 'rekey_ok', 'rekey_ok');
  ok((await cmd('Q', true)).includes('staged=1 key=01'), 'key staged, not applied yet');
  ok((await a.request({ op: 'commit', local: true })).op === 'commit_ok', 'local commit_ok');
  let q = await cmd('Q', true); ok(q.includes('local=1 st=local') && q.includes('staged=0 key=a0'), 'claimed locally, new key applied: ' + q);
  cmd('R 0');
  try { await mk(0).connect(); ok(false, 'old key refused'); } catch (e) { ok(/auth_failed|mismatch/.test(e.message), 'old key refused after rekey'); }
  cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect();
  ok(c1.state === 'local' && c1.local === true && c1.config === true, 'new key works; local state allows local control and config');
  ok((await a.request({ op: 'widget_set', slot: 'relay', value: '1' })).op === 'ok', 'local control with no cloud');

  // 3. a claim that is interrupted changes nothing
  cmd('ST unclaimed 0 0 0'); cmd('R 0'); a = mk(0, NEWKEY); await a.connect();
  ok((await a.request({ op: 'rekey', key: 'b1'.repeat(16) })).op === 'rekey_ok', 'second rekey staged');
  cmd('R 0'); q = await cmd('Q', true); ok(q.includes('staged=0 key=a0'), 'staged key dropped when the session ends: ' + q);

  // 4. cloud state: local control yes, config no (until recovery), status, cloud_off / cloud_on
  cmd('ST cloud 0 1 1'); cmd('ZC 0'); cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect();
  ok(c1.state === 'cloud' && c1.config === false && c1.local === true, 'cloud: local yes, config no');
  ok((await a.request({ op: 'rekey', key: 'b1'.repeat(16) })).code === 'not_allowed', 'rekey blocked on the cloud');
  ok((await a.request({ op: 'commit', local: true })).code === 'not_allowed', 'local commit blocked on the cloud');
  r = await a.request({ op: 'status' }); ok(r.op === 'status' && r.state === 'cloud' && r.online === true && r.recovery === false && r.power === 'mains' && r.sessions === 1, 'status ' + JSON.stringify(r));
  ok(r.lib === '2.1.0' && Array.isArray(r.feat) && r.feat.includes('local') && r.feat.includes('cloud_switch'), 'status reports the library version and features ' + JSON.stringify(r));
  ok((await a.request({ op: 'cloud_off' })).op === 'cloud_off_ok', 'cloud_off_ok');
  ok((await a.request({ op: 'status' })).state === 'local', 'status says local');
  ok((await a.request({ op: 'cloud_off' })).op === 'cloud_off_ok', 'cloud_off is idempotent');
  ok((await a.request({ op: 'cloud_on' })).code === 'no_credentials', 'cloud_on without credentials');
  cmd('ZC 1');
  ok((await a.request({ op: 'cloud_on' })).op === 'cloud_on_ok', 'cloud_on_ok');
  ok((await a.request({ op: 'cloud_on' })).op === 'cloud_on_ok', 'cloud_on is idempotent');
  q = await cmd('Q', true); ok(q.includes('st=cloud off=1 on=1'), 'host saw one off and one on: ' + q);
  cmd('ST cloud 1 0 1'); cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect();
  ok(c1.config === true && c1.recovery === true, 'cloud + recovery window: config allowed');

  // 4b. an owner can change just the Wi-Fi on a running cloud device; nothing else
  cmd('ST cloud 0 1 1'); cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect();
  ok(c1.config === false && c1.wifi === true, 'cloud: wifi-only config is offered');
  r = await a.request({ op: 'config', wifi: { ssid: 'x', pass: 'y' }, mqtt: { password: 'secretpw' } }); ok(r.code === 'not_allowed', 'wifi + server settings refused ' + JSON.stringify(r));
  r = await a.request({ op: 'config', mqtt: { password: 'secretpw' } }); ok(r.code === 'not_allowed', 'server settings alone refused');
  r = await a.request({ op: 'config', wifi: { ssid: 'newnet', pass: 'newpass1' } }); ok(r.op === 'config_ok', 'wifi-only config accepted');
  await cmd('P', true); const st2 = []; for (let i = 0; i < 3; i++) st2.push(await a.next());
  ok(st2.map(s => s.step || s.op).join() === 'wifi,time,test_ok', 'wifi-only test skips the server ' + st2.map(s => s.step || s.op));
  ok((await a.request({ op: 'commit' })).op === 'commit_ok', 'wifi-only commit');
  ok((await cmd('Q', true)).includes('ssid=newnet'), 'new network saved');
  cmd('ST unclaimed 0 0 0'); cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect(); ok(c1.wifi === true, 'unclaimed also accepts wifi config');
  cmd('ST local 0 0 0'); cmd('R 0'); a = mk(0, NEWKEY); c1 = await a.connect();
  r = await a.request({ op: 'status' }); ok(r.ssid === 'newnet', 'status reports the network name ' + JSON.stringify(r));
  cmd('ST cloud 0 1 1'); cmd('R 0'); a = mk(0, NEWKEY); await a.connect();

  // 5. status pushes reach subscribed sessions only
  ok((await a.request({ op: 'subscribe' })).op === 'ok', 'subscribe again');
  cmd('ST cloud 0 1 1'); cmd('US 0'); r = await a.next(); ok(r.op === 'status' && r.online === true, 'status push ' + JSON.stringify(r));
  b2 = mk(1, NEWKEY); await b2.connect(); cmd('US 1'); await tick(30); ok(b2.queue.length === 0, 'no push without subscribe');
  cmd('R 1');

  // 6. idle rule for the slot policy: only real activity counts
  cmd('T 100000'); cmd('R 0'); a = mk(0, NEWKEY); cmd('A 0'); await a.connect();
  cmd('T 110000'); ok((await cmd('X 0', true)) === 'S idle=0', 'not idle after 10 s');
  cmd('T 131000'); ok((await cmd('X 0', true)) === 'S idle=1', 'idle after 31 s');
  await a.request({ op: 'ping' }); await a.request({ op: 'status' }); await a.request({ op: 'subscribe' });
  ok((await cmd('X 0', true)) === 'S idle=1', 'ping, status and subscribe do not count as activity');
  await a.request({ op: 'widget_get', slot: 'relay' });
  ok((await cmd('X 0', true)) === 'S idle=0', 'widget_get is activity');
  cmd('T 170000'); ok((await cmd('X 0', true)) === 'S idle=1', 'idle again 30 s later');
  await a.request({ op: 'config', wifi: { ssid: 'x', pass: 'y' } });
  ok((await cmd('X 0', true)) === 'S idle=0', 'a refused op still counts as activity');

  // 7. displaced and busy notices
  cmd('Y 0'); r = await a.next(); ok(r.op === 'error' && r.code === 'displaced', 'displaced notice (encrypted) ' + JSON.stringify(r));
  cmd('R 0'); cmd('B 1'); try { await mk(1, NEWKEY).connect(); ok(false, 'busy'); } catch (e) { ok(e.message === 'busy' || (e.msg && e.msg.code === 'busy'), 'busy answered to hello'); }
  cmd('R 1'); ok((await mk(1, NEWKEY).connect()).op === 'challenge', 'busy cleared when the link is reused');
  console.log(`${pass} passed, ${fail} failed`); sim.kill(); process.exit(fail ? 1 : 0);
})().catch(e => { console.log('ERR', e); sim.kill(); process.exit(1); });
