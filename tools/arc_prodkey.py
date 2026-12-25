#!/usr/bin/env python3
"""Generate an offline, passphrase-protected Ed25519 production signing key for Zikriyonium Arc.

  python3 tools/arc_prodkey.py gen --key-out ~/arc-prod-keys/arc_prod.key.enc --pub-out keys/arc_prod.pub

The private key is encrypted with PBKDF2-HMAC-SHA256 + AES-256-GCM (JSON envelope) and
must NEVER be stored inside the git repository or committed. Only the public key (.pub)
belongs in keys/arc_prod.pub.
"""
import argparse
import base64
import getpass
import json
import os
import sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.pbkdf2 import PBKDF2HMAC

KDF_ITERS = 600_000


def derive_key(passphrase: str, salt: bytes) -> bytes:
    kdf = PBKDF2HMAC(algorithm=hashes.SHA256(), length=32, salt=salt, iterations=KDF_ITERS)
    return kdf.derive(passphrase.encode("utf-8"))


def encrypt_seed(seed: bytes, passphrase: str) -> dict:
    salt = os.urandom(16)
    nonce = os.urandom(12)
    key = derive_key(passphrase, salt)
    ct = AESGCM(key).encrypt(nonce, seed, b"ARC-PROD-KEY-V1")
    return {
        "format": "arc-prod-key-v1",
        "kdf": "pbkdf2-sha256",
        "iterations": KDF_ITERS,
        "salt": base64.b64encode(salt).decode("ascii"),
        "nonce": base64.b64encode(nonce).decode("ascii"),
        "ciphertext": base64.b64encode(ct).decode("ascii"),
    }


def decrypt_seed(path: str, passphrase: str) -> bytes:
    with open(path, "r", encoding="utf-8") as f:
        env = json.load(f)
    if env.get("format") != "arc-prod-key-v1":
        sys.exit(f"error: unsupported encrypted key format in {path}")
    salt = base64.b64decode(env["salt"])
    nonce = base64.b64decode(env["nonce"])
    ct = base64.b64decode(env["ciphertext"])
    kdf = PBKDF2HMAC(algorithm=hashes.SHA256(), length=32, salt=salt, iterations=int(env["iterations"]))
    key = kdf.derive(passphrase.encode("utf-8"))
    try:
        return AESGCM(key).decrypt(nonce, ct, b"ARC-PROD-KEY-V1")
    except Exception:
        sys.exit("error: wrong passphrase or corrupted production key file")


def inside_repo(path: str) -> bool:
    cur = os.path.dirname(os.path.abspath(path))
    while True:
        if os.path.exists(os.path.join(cur, ".git")) or os.path.exists(os.path.join(cur, "Makefile")):
            # If the target path is inside the project root, refuse unless --allow-in-repo
            if os.path.exists(os.path.join(cur, "Makefile")) and os.path.exists(os.path.join(cur, "boot")):
                return True
        parent = os.path.dirname(cur)
        if parent == cur:
            return False
        cur = parent


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gen", help="generate passphrase-protected production keypair")
    g.add_argument("--key-out", required=True, help="private key path OUTSIDE repo (e.g. ~/arc-prod-keys/arc_prod.key.enc)")
    g.add_argument("--pub-out", default="keys/arc_prod.pub", help="public key path in repo (default: keys/arc_prod.pub)")
    g.add_argument("--force", action="store_true")
    g.add_argument("--allow-in-repo", action="store_true", help="bypass repo-directory safety check (not recommended)")
    args = ap.parse_args()

    if not args.allow_in_repo and inside_repo(args.key_out):
        sys.exit(f"REFUSED: {args.key_out} is inside the project directory! Store production private key outside the repo (e.g. ~/arc-prod-keys/arc_prod.key.enc or USB drive).")

    if (os.path.exists(args.key_out) or os.path.exists(args.pub_out)) and not args.force:
        sys.exit(f"refusing to overwrite {args.key_out} / {args.pub_out} (use --force)")

    pw1 = os.environ.get("ARC_PROD_PASSPHRASE") or getpass.getpass("Enter production key passphrase: ")
    if not pw1:
        sys.exit("error: passphrase cannot be empty")
    if "ARC_PROD_PASSPHRASE" not in os.environ:
        pw2 = getpass.getpass("Confirm passphrase: ")
        if pw1 != pw2:
            sys.exit("error: passphrases do not match")

    seed = os.urandom(32)
    priv = Ed25519PrivateKey.from_private_bytes(seed)
    pub = priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)

    os.makedirs(os.path.dirname(os.path.abspath(args.key_out)), exist_ok=True)
    fd = os.open(args.key_out, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(encrypt_seed(seed, pw1), f, indent=2)
        f.write("\n")

    os.makedirs(os.path.dirname(os.path.abspath(args.pub_out)), exist_ok=True)
    with open(args.pub_out, "w", encoding="utf-8") as f:
        f.write(pub.hex() + "\n")

    print(f"production key id {pub[:4].hex()} -> private: {args.key_out} (encrypted), public: {args.pub_out}")


if __name__ == "__main__":
    main()
