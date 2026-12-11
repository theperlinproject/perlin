"""Loopback protocol 763 login with compression and a 64-bit keepalive."""
import socket
import struct
import subprocess
import sys
import zlib


def read_frame(client):
    prefix = client.recv(1)
    assert prefix, "connection closed before frame"
    length = prefix[0]
    assert length < 128
    return client.recv(length, socket.MSG_WAITALL)


def frame(body):
    assert len(body) < 128
    return bytes([len(body)]) + body


def compressed(body):
    if len(body) < 16:
        return frame(b"\x00" + body)
    return frame(bytes([len(body)]) + zlib.compress(body))


def test_login(profile):
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen()
        server.settimeout(8)
        port = server.getsockname()[1]
        args = [sys.argv[1], str(port)]
        if profile:
            args.append(profile.hex())
        process = subprocess.Popen(args)

        try:
            connection, _ = server.accept()
            with connection:
                connection.settimeout(8)
                handshake = b"\x00\xfb\x05\x09127.0.0.1" + struct.pack(">HB", port, 2)
                assert read_frame(connection) == handshake
                optional_id = b"\x01" + profile if profile else b"\x00"
                assert read_frame(connection) == b"\x00\x06Perlin" + optional_id

                connection.sendall(frame(b"\x04\x07\x06test:x"))
                assert read_frame(connection) == b"\x02\x07\x00"

                success = b"\x02" + bytes(range(16)) + b"\x06Perlin\x01\x01x\x01y\x00"
                challenge = bytes.fromhex("fedcba9876543210")
                connection.sendall(frame(b"\x03\x10") + compressed(success))
                delimiter = compressed(b"\x00")
                action_bar = compressed(b"\x46\x02{}")
                connection.sendall(delimiter + action_bar + compressed(b"\x23" + challenge) + delimiter)
                assert read_frame(connection) == b"\x00\x12" + challenge
                connection.sendall(compressed(b"\x32\x00\x00\x00\x01"))
                assert process.wait(timeout=8) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


test_login(None)
test_login(bytes(range(16)))
