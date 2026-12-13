# Widgeter Bluetooth protocol, WDGR2

Used for claiming, recovery, and local control. Everything after the handshake is encrypted and authenticated with keys derived from the **unit key**, a 128-bit secret that lives in the device's identity block and in the owner's account (the server hands it to the owner's app). Bluetooth pairing is not used.

> **Status (2026-11-21).** Sections marked **[NEW]** are the local/cloud mode design (see `claude/local-control-design.md` in the Widgeter project). They are implemented in library 2.1.0 and pass the host tests (`extras/host-test`), but have **not run on hardware yet**. WDGR2 has never shipped, so the additions need no compatibility handling: the protocol version stays `2`.

## Transport
- GATT service `db4d5bb1-e99a-4eaa-9fda-e17fabf14453`
- RX (app writes, write or write-without-response): `141c2eb1-0b5d-4618-b1a8-379a5615b62f`
- TX (device notifies): `5fdc12e9-7afd-43ea-9fad-e29f57e71a00`
- Advertised name: `<ble_prefix>-<last 6 chars of device id>` (e.g. `WDGR-1C0000`).
- The device serves up to 2 sessions. The BLE stack must accept 3 links (`WDGR_MAX_LINKS`) so a third phone can be admitted long enough to be answered; see "Session slots".
- Messages are UTF-8 JSON, at most 2048 bytes, split into chunks of at most (ATT MTU - 3) bytes. Each chunk starts with one header byte: bit 7 = final chunk, bits 0-6 = sequence (0 for the first chunk, then 1..127 and wrapping to 1).

## Device model [NEW]
A device has two saved flags. The Bluetooth connection preference (automatic or on request) is an app setting and the device does not know about it.

| Flag | Meaning |
|---|---|
| `owned` | The device has been claimed. Survives power loss and cloud changes. Cleared only by factory reset or a server `release`. |
| `cloudEnabled` | The device connects to WiFi and the server. Only meaningful when `owned`. |

| State | `owned` | `cloudEnabled` | Behavior |
|---|---|---|---|
| `unclaimed` | no | - | Advertises for claiming. Local control not allowed. |
| `local` | yes | no | No WiFi or server connection. Advertises. Local control allowed. |
| `cloud` | yes | yes | Connects to WiFi and the server. Advertises. Local control allowed, also while the internet is down. |

`recovery` is not a state. It is a flag that is true while the recovery window is open (a `cloud` device that has been offline about 5 minutes, or the 3 s button hold).

Transitions:

| From -> to | Trigger |
|---|---|
| `unclaimed` -> `local` | `rekey`, then `commit` with `local:true` |
| `unclaimed` -> `cloud` | `rekey` (optional), `config`, `test_ok`, `commit` |
| `local` -> `cloud` | `cloud_on` (stored credentials) or `config`, `test_ok`, `commit` (new credentials) |
| `cloud` -> `local` | `cloud_off` over Bluetooth, a server command, or repeated rejected logins (see below) |
| any owned state -> `unclaimed` | Factory reset (10 s button), or the server `release` command |

Rules:
- Turning the cloud off keeps the saved WiFi and server credentials, so turning it back on needs no re-entry.
- A rejected server login drops a `cloud` device to `local` and keeps its owner. It does **not** return to `unclaimed`. The device raises the `CloudRejected` event.
- A `cloud` device that loses its connection keeps retrying. It does not leave `cloud`.

## Handshake (plain JSON)
1. app -> `{"op":"hello","v":2,"na":"<16 random bytes, hex>"}`
2. device -> `{"op":"challenge","v":2,"device_id","role","product","state":"unclaimed|local|cloud","recovery":bool,"config":bool,"wifi":bool,"local":bool,"power":"mains|battery","nd":"<16 bytes hex>","dp":"<hex>"}`
   `dp = HMAC-SHA256(Ku, "WDGR2/dev" || na || nd)`. The app verifies `dp`, which proves the device holds the unit key.
   **[NEW]** `state` takes the three values above (it replaces `provisioning|running|recovery`), and `recovery` and `power` are new fields. `config`, `wifi` and `local` are computed as in "Permissions".
3. app -> `{"op":"auth","ap":"<hex>"}`, `ap = HMAC-SHA256(Ku, "WDGR2/app" || na || nd)`
4. device -> `{"op":"auth_ok"}`, or `{"op":"error","code":"auth_failed"}`.

Five failed authentications (across all connections) lock the device for 60 s (`error: locked`). An unfinished handshake times out after 30 s.

Session keys: `Kenc = HMAC(Ku, "WDGR2/enc" || na || nd)`, `Kmac = HMAC(Ku, "WDGR2/mac" || na || nd)`.

## Secure messages
After `auth_ok` every message is an envelope `{"op":"s","c":<counter>,"ct":"<hex>","tag":"<hex>"}`.
- `dir` is 0 for app -> device and 1 for device -> app. Each direction has its own counter that starts at 1 and must strictly increase.
- Keystream block `i` (32 bytes) = `HMAC(Kenc, "WDGR2/ks" || dir || u32be(c) || u32be(i))`; `ct = plaintext XOR keystream`.
- `tag = HMAC(Kmac, "WDGR2/msg" || dir || u32be(c) || ct)`.
- The plaintext is a JSON object, at most 880 bytes. Envelope errors (not encrypted): `bad_counter`, `bad_tag`, `bad_ciphertext`.

## Permissions [NEW]
Three checks, computed from the device state and shown in the challenge as `config`, `wifi` and `local`.

| Check | True when |
|---|---|
| `config` (claim, server settings, `commit{local}`, `rekey`) | state is `unclaimed` or `local`, or state is `cloud` and `recovery` is true |
| `wifi` (a `config` that carries only `wifi`, then `commit`) | `config` is true, **or** `local` is true: an owner can change the Wi-Fi whenever they can reach the device |
| `local` (widget ops, `status`, `cloud_off`, `cloud_on`, subscribe) | state is `local` or `cloud` (that is, `owned`), and local control has not been switched off by the firmware |

Otherwise the device answers `error{code:"not_allowed"}`. A `config` containing `mqtt` needs the `config` check; one with only `wifi` needs `wifi`. An unclaimed device allows `config` only; it does not allow `local`.

## Inner operations
| app -> device | device -> app |
|---|---|
| `ping` | `pong` |
| `config` with `wifi:{ssid,pass}` and/or `mqtt:{password,host?,port?}` | `config_ok`, then `progress{step: wifi\|time\|mqtt}`, then `test_ok` or `test_failed{code}` |
| `rekey{key:"<32 hex>"}` **[NEW]** | `rekey_ok` (the key is staged, applied at `commit`) |
| `commit` (only after `test_ok`) | `commit_ok` (the device restarts about 2.5 s later) |
| `commit{local:true}` **[NEW]** (only from `unclaimed` after `rekey`, or from `local`) | `commit_ok` (no WiFi test, ends in `local`) |
| `status` **[NEW]** | `status{state,recovery,online,power,sessions,ssid}` |
| `cloud_off` **[NEW]** | `cloud_off_ok` (device stops WiFi and MQTT, ends in `local`) |
| `cloud_on` **[NEW]** | `cloud_on_ok` (device starts connecting with stored credentials) or `error{code:"no_credentials"}` |
| `widget_set{slot,value}` | `ok{re}` or `error{code}` |
| `widget_get{slot}` | `value{slot,value}` |
| `state` | `state{widgets:{slot:value}}` |
| `subscribe` / `unsubscribe` | `ok{re}`, then unsolicited `value{slot,value}` pushes |

Test failure codes: `wifi_not_found`, `wifi_auth_failed`, `wifi_no_ip`, `time_failed`, `mqtt_unreachable`, `mqtt_auth_failed`. After a failure the app may send a corrected `config` on the same session.

Error codes in secure replies: `bad_json`, `unknown_op`, `bad_state`, `not_allowed`, `invalid_config`, `invalid_value`, `unknown_slot`, `storage_failed`, and **[NEW]** `no_credentials`, `rekey_required`, `busy`, `displaced`. `rekey_required` answers `commit{local:true}` from an unclaimed device that has not been sent a `rekey`.

### `rekey` and why claim order matters [NEW]
A local-only kit never talks to the server, so nothing replaces the unit key the manufacturer flashed. `rekey` does that over the encrypted session. The device stages the new key and applies it only at `commit`, together with `owned` (and `cloudEnabled` if WiFi was configured). If the session drops before `commit`, nothing changes.

The key is the only way back in, so the app must not lose it. The **server issues the new key** (the claim call returns `unit_key`, the key the device has now, and `new_unit_key`) and keeps it as *pending* until confirmed. Required order:
1. The app claims the kit (server call). The server returns the current and the new key and stores the new one as pending.
2. The app authenticates with the current key, sends `rekey{new}`, then `commit` (or `commit{local:true}`).
3. After `commit_ok`, the app calls `unitProvisioned`; the server makes the pending key the active one.
If step 3 never happens (app killed, no internet), the next sign-in calls `getUnitKey`, which returns the current key and the pending key. The app tries them against the device: the new key authenticating means the commit succeeded (confirm it), the old key authenticating means it did not (redo steps 2 and 3, the server returns the same pending key on a retried claim).

### Changing only the Wi-Fi [NEW]
`config{wifi:{ssid,pass}}` then `commit` changes the network of an owned device at any time, including a healthy cloud device, so an app can update all of a user's devices at once. The device tests the new network (Wi-Fi, time, and the server if it is on the cloud) before anything is saved, so a wrong password (`test_failed`) leaves the old network in place; the device is off the cloud for up to about 30 s while it tests, then returns to the old network. A local-mode device with cloud off does not test the server, because it is not using it. A Wi-Fi-only commit never changes `owned` or `cloudEnabled`, never touches the server password, and restarts the device about 2.5 s after `commit_ok`.

### `cloud_off` and `cloud_on` [NEW]
Server command `cloud_off` (MQTT, `d/<id>/sys`) [NEW]: sent when the owner takes the kit out of the cloud profile. The device acknowledges, forgets the server password (the server has revoked it), and goes to `local`; owner, Wi-Fi and key are kept. Because the password is gone, a later `cloud_on` answers `no_credentials` and the app sends fresh credentials with `config` + `commit`.

Both require `local`. `cloud_off` takes the device to `local` immediately and keeps stored credentials. It works with no internet, which is the case for an outage. `cloud_on` needs the stored WiFi and server credentials; with none it answers `no_credentials` and the app should use `config` + `commit` instead. `cloud_on_ok` does not mean the connection succeeded. The app learns that from the `status` push (`online:true`).

### `status` and pushes [NEW]
`status` returns the current `state`, `recovery`, `online` (connected to the server right now), `power`, `sessions` (open sessions) and `ssid` (the saved Wi-Fi network name, empty if none), so an app can group devices by network. It also returns `lib` (the library version, for example `2.1.0`) and `feat` (a list of the capabilities this library has, for example `["local","cloud_switch"]`; later `rules`, `relay`). The app decides what a unit can do from `feat`, not from the version number. A unit whose status has no `feat` was built with a library older than 2.1.0. The same two fields are in the MQTT `status` message when the unit is online. Names in `feat` are never renamed; unknown names are ignored by the app. A subscribed session also receives an unsolicited `status` whenever `state`, `recovery` or `online` changes, next to the `value` pushes.

## Session slots [NEW]
The device holds at most 2 sessions (`WDGR_MAX_SESSIONS`). When a third phone connects:
1. A session is **idle** when 30 s (`WDGR_IDLE_MS`) have passed since it connected, finished the handshake, or last sent a real operation. Real operations are everything except `ping`, `status`, `subscribe` and `unsubscribe` (a refused operation still counts). So an app holding an automatic connection with keepalives and status polls is idle.
2. If a session is idle, the device sends `error{code:"displaced"}` on it (encrypted, plain if the handshake had not finished) and disconnects it 300 ms later, the one idle longest if both are. The newcomer is served normally.
3. If neither is idle, the newcomer's `hello` is answered with a plain `error{code:"busy"}` and the device disconnects it after 3 s.

An app that receives `displaced` must not reconnect automatically for 60 s, or until the user acts. Otherwise two phones on Automatic would displace each other forever.

## Battery devices [NEW]
`power` in the challenge is `mains` (default) or `battery`, set by the firmware (`widgeter.setPower`). A `battery` device advertises only during a wake window (after a button press or a wake-up) and may drop sessions when it goes back to sleep. The app uses `power` and the product definition to show "press the button to wake" and to hide the Automatic connection option. The v2.0 firmware does not implement battery sleep behavior; the field only needs to exist.

## Library API changes [NEW]
(`Widgeter.h`, to be implemented.)
- `setLocalControl(bool)` defaults to `true` (today `false`).
- `setPower(WidgeterPower)`: `WidgeterPower::Mains` (default) or `Battery`.
- `owned()` and `cloudEnabled()` accessors next to `claimed()` (`claimed()` stays as an alias of `owned()`).
- Events: `Provisioning` is renamed `Unclaimed`; added `LocalMode` (entered `local`), `CloudRejected` (server refused the login, device dropped to `local`), `SessionDisplaced`. `Released` is raised when the device goes back to `unclaimed`.
- The device no longer needs both WiFi and MQTT credentials to be `owned`; only `cloudEnabled` needs them.

## Not verified on hardware
- That the NimBLE stack really accepts 3 simultaneous links on every chip (ESP32, S3, C3, C6) with `CONFIG_BT_NIMBLE_MAX_CONNECTIONS` at its default, and that the `displaced` notice is delivered before the disconnect 300 ms later.
- Heap use with WiFi, TLS, MQTT and 3 session buffers on the C3.
- That `state` replies for many long widget values fit in 880 bytes of plaintext.
- Behavior of `cloud_off` while the radio is busy connecting (WiFi is switched off with `WiFi.disconnect(true)`).

## Open items
- **Factory reset and the unit key.** A reset keeps the rotated key, so after a button reset the previous owner's account still holds the key that opens the device. The server must hand that key to the next owner when the old owner releases the kit (kit key custody is a backend matter).
- Battery sleep behavior is not implemented; `setPower(Battery)` only changes the reported `power`.

## Reference
`extras/reference-client/wdgr2.js` is a complete client; `extras/host-test/test.js` shows every operation. `request()` in the client is generic, so the new operations need no client changes; `test.js` and `core_test.cpp` cover them.
