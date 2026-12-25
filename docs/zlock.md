# Z-Lock: administrator control of a board

An administrator can **lock** or **disable** a board by its **board id** (`ARC-ESP32-<MAC>`), by its
**tower id**, or for **all** boards. Unlocking needs the **unlock key** chosen when locking.

| State    | Sensors | Uplink / install / config / apps |
|----------|---------|----------------------------------|
| normal   | yes     | yes                              |
| locked   | yes     | refused                          |
| disabled | no      | refused (only the admin console runs) |

## Keys
* **Admin key** (Ed25519): signs lock / disable / admin-unlock / set-tower commands. The board only
  trusts the public half compiled into the image (`keys/zarc_admin.pub`).
  Production: generate it **offline** (`python3 tools/zarc_admin.py gen-key --out <offline-dir>/zarc_admin_prod`,
  passphrase-protected), keep it on an encrypted USB drive plus an offline backup, never in git/cloud.
  `make release` needs `PROD_ADMIN_PUB=<that .pub>` and refuses the development admin key.
* **Unlock key**: a secret you type when locking. Only a public key derived from it (scrypt) is sent to the
  board; unlocking signs a fresh challenge, so the secret never crosses the wire.

## Use (board on COM4, 115200 baud, tool run from Windows or WSL)
```
python3 tools/zarc_admin.py set-tower --board ARC-ESP32-AABBCCDDEEFF --tower-id REOTI-01 --port COM4
python3 tools/zarc_admin.py lock    --tower REOTI-01 --port COM4      # asks for the unlock key twice
python3 tools/zarc_admin.py disable --board ARC-ESP32-AABBCCDDEEFF --port COM4
python3 tools/zarc_admin.py unlock  --port COM4                         # asks for the unlock key
python3 tools/zarc_admin.py admin-unlock --tower REOTI-01 --port COM4   # recovery with the admin key
python3 tools/zarc_admin.py status  --port COM4
```
Without `--port` the tool prints a `ZLK CMD ...` line you can paste into any serial terminal.
A state change restarts the board; the state is stored in the flash config store and survives power loss.

## Protection built in
Signed commands (Ed25519); a counter that must increase (captured commands cannot be replayed); commands for
another board/tower are ignored without consuming the counter; after 3 wrong unlock attempts a growing delay
(15 s up to 1 h) applies, also across reboots; a damaged lock record fails closed (locked, admin-only recovery).

## Honest limits
This is a software lock. Someone with physical access can erase the whole flash (`esptool erase_flash`) and
start over. Real theft protection also needs ESP32 Secure Boot v2 + Flash Encryption (eFuses), which is planned.
The hardware random generator is only a certified TRNG while the radio runs; Z-Lock mixes it with timing and a counter.
