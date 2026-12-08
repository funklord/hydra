#!/usr/bin/env python3
"""What a site's server does to wake its service worker: try_push's other half.

    push_send.py keys <vapid.pem>                       prints the public key
    push_send.py send <vapid.pem> <sub.json> <text>     posts one message

Web Push from the RFCs, nothing else: RFC 8291's aes128gcm encryption of the
message to the subscription's keys, RFC 8292's VAPID signature, RFC 8030's
POST to the subscription's endpoint. Uses `cryptography` and the standard
library only.
"""
import base64
import json
import os
import sys
import time
import urllib.request
from urllib.parse import urlsplit

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.hkdf import HKDF


def b64u(b):
	return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def unb64u(s):
	return base64.urlsafe_b64decode(s + "=" * (-len(s) % 4))


def point(key):
	return key.public_key().public_bytes(serialization.Encoding.X962,
	                                     serialization.PublicFormat.UncompressedPoint)


def hkdf(salt, ikm, info, length):
	return HKDF(algorithm=hashes.SHA256(), length=length, salt=salt, info=info).derive(ikm)


def encrypt(sub, plaintext):
	"""RFC 8291: one record, aes128gcm."""
	ua_public = unb64u(sub["keys"]["p256dh"])
	auth = unb64u(sub["keys"]["auth"])
	as_key = ec.generate_private_key(ec.SECP256R1())
	as_public = point(as_key)
	ua = ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), ua_public)
	shared = as_key.exchange(ec.ECDH(), ua)
	ikm = hkdf(auth, shared, b"WebPush: info\x00" + ua_public + as_public, 32)
	salt = os.urandom(16)
	cek = hkdf(salt, ikm, b"Content-Encoding: aes128gcm\x00", 16)
	nonce = hkdf(salt, ikm, b"Content-Encoding: nonce\x00", 12)
	body = AESGCM(cek).encrypt(nonce, plaintext + b"\x02", None)
	rs = 4096
	header = salt + rs.to_bytes(4, "big") + bytes([len(as_public)]) + as_public
	return header + body


def vapid(pem_path, endpoint):
	"""RFC 8292: an ES256 JWT for the endpoint's origin."""
	with open(pem_path, "rb") as f:
		key = serialization.load_pem_private_key(f.read(), password=None)
	parts = urlsplit(endpoint)
	claims = {"aud": f"{parts.scheme}://{parts.netloc}", "exp": int(time.time()) + 3600,
	          "sub": "mailto:push-test@example.invalid"}
	head = b64u(json.dumps({"typ": "JWT", "alg": "ES256"}).encode())
	body = b64u(json.dumps(claims).encode())
	der = key.sign(f"{head}.{body}".encode(), ec.ECDSA(hashes.SHA256()))
	r, s = decode_dss_signature(der)
	sig = b64u(r.to_bytes(32, "big") + s.to_bytes(32, "big"))
	return f"vapid t={head}.{body}.{sig}, k={b64u(point(key))}"


def main(argv):
	if len(argv) == 3 and argv[1] == "keys":
		key = ec.generate_private_key(ec.SECP256R1())
		with open(argv[2], "wb") as f:
			f.write(key.private_bytes(serialization.Encoding.PEM,
			                          serialization.PrivateFormat.PKCS8,
			                          serialization.NoEncryption()))
		print(b64u(point(key)))
		return 0
	if len(argv) == 5 and argv[1] == "send":
		with open(argv[3]) as f:
			sub = json.load(f)
		req = urllib.request.Request(sub["endpoint"], data=encrypt(sub, argv[4].encode()),
		                             method="POST")
		req.add_header("TTL", "60")
		req.add_header("Content-Encoding", "aes128gcm")
		req.add_header("Authorization", vapid(argv[2], sub["endpoint"]))
		try:
			with urllib.request.urlopen(req, timeout=20) as r:
				print(f"push service answered {r.status}")
				return 0 if 200 <= r.status < 300 else 1
		except urllib.error.HTTPError as e:
			print(f"push service answered {e.code}: {e.read()[:200]!r}")
			return 1
	print(__doc__)
	return 2


if __name__ == "__main__":
	sys.exit(main(sys.argv))
