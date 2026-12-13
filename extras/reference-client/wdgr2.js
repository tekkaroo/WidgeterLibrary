// Reference WDGR2 client (app side). Transport-agnostic: give it send(chunkBytes) and call
// onChunk(bytes) for every notification. Used by the host tests and as the basis for the app.
'use strict';
const crypto = require('crypto');
const hmac = (key, ...parts) => { const h = crypto.createHmac('sha256', key); parts.forEach(p => h.update(p)); return h.digest(); };
const u32 = n => { const b = Buffer.alloc(4); b.writeUInt32BE(n >>> 0); return b; };

class Wdgr2Client {
  constructor(unitKeyHex, send, maxChunk = 40) {
    this.ku = Buffer.from(unitKeyHex, 'hex'); this.send = send; this.maxChunk = maxChunk;
    this.rx = []; this.rxSeq = 0; this.waiters = []; this.queue = []; this.counter = 0; this.devCounter = 0; this.authed = false;
  }
  _sendJson(obj) {
    const data = Buffer.from(JSON.stringify(obj)); const per = this.maxChunk - 1; let seq = 0;
    for (let off = 0; off === 0 || off < data.length; off += per) {
      const part = data.subarray(off, off + per); const last = off + per >= data.length;
      this.send(Buffer.concat([Buffer.from([seq | (last ? 0x80 : 0)]), part])); seq = seq >= 127 ? 1 : seq + 1;
    }
  }
  onChunk(b) {
    this.rx.push(b.subarray(1));
    if (b[0] & 0x80) { const msg = JSON.parse(Buffer.concat(this.rx).toString()); this.rx = []; this._deliver(msg); }
  }
  _deliver(msg) {
    if (msg.op === 's') {
      if (msg.c <= this.devCounter) throw new Error('device counter not increasing');
      const ct = Buffer.from(msg.ct, 'hex');
      const tag = hmac(this.macKey, 'WDGR2/msg', Buffer.from([1]), u32(msg.c), ct).toString('hex');
      if (tag !== msg.tag) throw new Error('bad device tag');
      this.devCounter = msg.c; msg = JSON.parse(this._xor(1, msg.c, ct).toString());
    }
    const w = this.waiters.shift(); if (w) w(msg); else this.queue.push(msg);
  }
  _xor(dir, c, data) {
    const out = Buffer.from(data);
    for (let i = 0, off = 0; off < out.length; i++, off += 32) {
      const ks = hmac(this.encKey, 'WDGR2/ks', Buffer.from([dir]), u32(c), u32(i));
      for (let j = 0; j < 32 && off + j < out.length; j++) out[off + j] ^= ks[j];
    }
    return out;
  }
  next() { return this.queue.length ? Promise.resolve(this.queue.shift()) : new Promise(r => this.waiters.push(r)); }
  async connect() {
    this.na = crypto.randomBytes(16);
    this._sendJson({ op: 'hello', v: 2, na: this.na.toString('hex') });
    const ch = await this.next(); if (ch.op !== 'challenge') throw Object.assign(new Error(ch.code || 'no challenge'), { msg: ch });
    this.challenge = ch; const nd = Buffer.from(ch.nd, 'hex');
    const dp = hmac(this.ku, 'WDGR2/dev', this.na, nd).toString('hex');
    if (dp !== ch.dp && !this.attack) throw new Error('device proof mismatch');
    this._sendJson({ op: 'auth', ap: hmac(this.ku, 'WDGR2/app', this.na, nd).toString('hex') });
    this.encKey = hmac(this.ku, 'WDGR2/enc', this.na, nd); this.macKey = hmac(this.ku, 'WDGR2/mac', this.na, nd);
    const ok = await this.next(); if (ok.op !== 'auth_ok') throw Object.assign(new Error(ok.code || 'auth failed'), { msg: ok });
    this.authed = true; return ch;
  }
  async request(inner) {
    const c = ++this.counter; const ct = this._xor(0, c, Buffer.from(JSON.stringify(inner)));
    this._sendJson({ op: 's', c, ct: ct.toString('hex'), tag: hmac(this.macKey, 'WDGR2/msg', Buffer.from([0]), u32(c), ct).toString('hex') });
    return this.next();
  }
}
module.exports = { Wdgr2Client };
