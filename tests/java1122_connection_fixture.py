"""Loopback-only 1.12.2 protocol 340 fixture. No public server or credentials."""
import socket
import struct
import subprocess
import sys
import zlib


def var(n):
    result = bytearray()
    while n >= 128:
        result.append((n & 127) | 128)
        n >>= 7
    result.append(n)
    return bytes(result)


def text(s):
    data = s.encode()
    return var(len(data)) + data


def frame(pid, body=b'', threshold=-1):
    data = var(pid) + body
    if threshold >= 0:
        data = var(len(data)) + zlib.compress(data) if len(data) >= threshold else b'\0' + data
    return var(len(data)) + data


def exact(sock, n):
    data = b''
    while len(data) < n:
        part = sock.recv(n - len(data))
        assert part, 'socket closed unexpectedly'
        data += part
    return data


def read_frame(sock):
    size = 0
    for i in range(5):
        b = exact(sock, 1)[0]
        size |= (b & 127) << (i * 7)
        if b < 128:
            return exact(sock, size)
    raise ValueError('bad length')


def unpack_frame(sock):
    data = read_frame(sock)
    size = 0
    for i, byte in enumerate(data[:5]):
        size |= (byte & 127) << (i * 7)
        if byte < 128:
            result = zlib.decompress(data[i+1:]) if size else data[i+1:]
            assert not size or len(result) == size
            return result
    raise ValueError('bad compression length')


with socket.socket() as server:
    server.bind(('127.0.0.1', 0))
    server.listen()
    server.settimeout(10)
    port = server.getsockname()[1]
    proc = subprocess.Popen([sys.argv[1], str(port)])
    try:
        conn, _ = server.accept()
        with conn:
            conn.settimeout(10)
            assert read_frame(conn) == b'\0' + var(340) + text('127.0.0.1') + struct.pack('>H', port) + b'\2'
            assert read_frame(conn) == b'\0' + text('Perlin')
            threshold = 16
            join = struct.pack('>iBiBB', 42, 1, -1, 2, 10) + text('default') + b'\0'
            spawn = ((-10 & 0x3ffffff) << 38) | (64 << 26) | 30
            keep = struct.pack('>Q', 0xabcdef0123456789)
            pose = struct.pack('>dddff', 1.5, 64.0, -5.25, 90.0, 15.0)
            packet = (frame(3, var(threshold)) +
                      frame(2, text('12345678-1234-1234-1234-123456789012') + text('Perlin'), threshold) +
                      frame(0x23, join, threshold) + frame(0x46, struct.pack('>Q', spawn), threshold) +
                      frame(0x1f, keep, threshold) + frame(0x2f, pose + b'\0' + var(77), threshold))
            for i in range(0, len(packet), 7):
                conn.sendall(packet[i:i+7])
            assert unpack_frame(conn) == b'\x0b' + keep
            assert unpack_frame(conn) == b'\0' + var(77)
            assert unpack_frame(conn) == b'\x0e' + pose + b'\0'
        assert proc.wait(timeout=10) == 0
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
