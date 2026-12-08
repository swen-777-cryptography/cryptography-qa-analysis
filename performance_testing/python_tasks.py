"""Python `pyca/cryptography` task builders for performance benchmarking.

Each builder prepares keys/inputs outside the timed window and returns a
zero-argument callable representing a single unit of work to be benchmarked.
"""

from __future__ import annotations

import datetime
import os
from dataclasses import dataclass
from typing import Callable

from cryptography import x509
from cryptography.cobblestone import (
    Cobblestone128Decryptor,
    Cobblestone128Encryptor,
)
from cryptography.fernet import Fernet
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.x509.oid import NameOID


@dataclass(frozen=True)
class PkiFixture:
    """In-memory PEM-encoded CA certificate, leaf certificate, and EC P-256 private key."""

    ca_pem: bytes
    leaf_pem: bytes
    key_pem: bytes
    ec_private_key: ec.EllipticCurvePrivateKey


def create_pki_fixture() -> PkiFixture:
    """Generate a CA cert, leaf cert, and EC P-256 keypair shared by Python and C benchmarks."""
    now = datetime.datetime.now(datetime.timezone.utc)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    leaf_key = ec.generate_private_key(ec.SECP256R1())

    def build_cert(
        subject_cn: str,
        issuer_cn: str,
        public_key: ec.EllipticCurvePublicKey,
        signing_key: ec.EllipticCurvePrivateKey,
        is_ca: bool,
    ) -> x509.Certificate:
        return (
            x509.CertificateBuilder()
            .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, subject_cn)]))
            .issuer_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, issuer_cn)]))
            .public_key(public_key)
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(minutes=5))
            .not_valid_after(now + datetime.timedelta(days=30))
            .add_extension(x509.BasicConstraints(ca=is_ca, path_length=None), critical=True)
            .sign(signing_key, hashes.SHA256())
        )

    ca_cert = build_cert("Bench CA", "Bench CA", ca_key.public_key(), ca_key, is_ca=True)
    leaf_cert = build_cert("bench.example", "Bench CA", leaf_key.public_key(), ca_key, is_ca=False)

    return PkiFixture(
        ca_pem=ca_cert.public_bytes(serialization.Encoding.PEM),
        leaf_pem=leaf_cert.public_bytes(serialization.Encoding.PEM),
        key_pem=leaf_key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.NoEncryption(),
        ),
        ec_private_key=leaf_key,
    )


def fernet_task(encrypt: bool, payload_size: int) -> Callable[[], bytes]:
    """Return a callable that encrypts or decrypts `payload_size` bytes with Fernet."""
    fernet = Fernet(Fernet.generate_key())
    plaintext = b"A" * payload_size
    if encrypt:
        return lambda: fernet.encrypt(plaintext)
    token = fernet.encrypt(plaintext)
    assert fernet.decrypt(token) == plaintext
    return lambda: fernet.decrypt(token)


def cobblestone_task(encrypt: bool, payload_size: int) -> Callable[[], bytes]:
    """Return a callable that encrypts or decrypts `payload_size` bytes with Cobblestone-128."""
    master_key = Cobblestone128Encryptor.generate_key()
    context = b"cryptography-test"
    plaintext = b"B" * payload_size

    def encrypt_once() -> bytes:
        encryptor = Cobblestone128Encryptor(master_key, context)
        return encryptor.update(plaintext) + encryptor.finalize()

    if encrypt:
        return encrypt_once

    ciphertext = encrypt_once()

    def decrypt_once() -> bytes:
        decryptor = Cobblestone128Decryptor(master_key, context)
        return decryptor.update(ciphertext) + decryptor.finalize()

    assert decrypt_once() == plaintext
    return decrypt_once


def aes128gcm_task(encrypt: bool, payload_size: int) -> Callable[[], bytes]:
    """Return a callable that encrypts or decrypts `payload_size` bytes with AES-128-GCM."""
    aead = AESGCM(os.urandom(16))
    nonce = os.urandom(12)
    plaintext = b"C" * payload_size
    if encrypt:
        return lambda: aead.encrypt(nonce, plaintext, None)
    ciphertext = aead.encrypt(nonce, plaintext, None)
    assert aead.decrypt(nonce, ciphertext, None) == plaintext
    return lambda: aead.decrypt(nonce, ciphertext, None)


def x509_parse_verify_task(pki: PkiFixture) -> Callable[[], None]:
    """Return a callable that parses CA + leaf PEM certificates and verifies the signature."""

    def parse_and_verify() -> None:
        ca_cert = x509.load_pem_x509_certificate(pki.ca_pem)
        leaf_cert = x509.load_pem_x509_certificate(pki.leaf_pem)
        leaf_cert.verify_directly_issued_by(ca_cert)

    parse_and_verify()
    return parse_and_verify


def ecdsa_p256_task(sign: bool, pki: PkiFixture) -> Callable[[], object]:
    """Return a callable that signs or verifies a 256-byte message using ECDSA P-256 + SHA-256."""
    message = b"\x42" * 256
    private_key = pki.ec_private_key
    if sign:
        return lambda: private_key.sign(message, ec.ECDSA(hashes.SHA256()))

    public_key = private_key.public_key()
    signature = private_key.sign(message, ec.ECDSA(hashes.SHA256()))
    public_key.verify(signature, message, ec.ECDSA(hashes.SHA256()))
    return lambda: public_key.verify(signature, message, ec.ECDSA(hashes.SHA256()))
