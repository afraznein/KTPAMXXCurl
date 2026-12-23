#!/usr/bin/env python3
"""Runs a test binary against two loopback keep-alive servers, HTTPS and HTTP.

  keepalive_server.py <binary>   -> <binary> <https url> <http url> <ca bundle>

The HTTPS certificate hangs off a three-level P-384 chain, the shape a public ECDSA CA
issues. Session tickets are off, so every reconnect is a full handshake. Exits with the
binary's code, or 2 if the servers could not be set up.
"""
import os
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


def openssl(*args):
    subprocess.run(["openssl", *args], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def make_cert(directory, name, curve, issuer, is_ca):
    path = os.path.join(directory, name)
    openssl("ecparam", "-name", curve, "-genkey", "-noout", "-out", path + ".key")
    openssl("req", "-new", "-key", path + ".key", "-subj", "/CN=" + name, "-out", path + ".csr")
    with open(path + ".ext", "w", newline="\n") as f:
        f.write("basicConstraints=critical,CA:%s\nsubjectAltName=DNS:localhost,IP:127.0.0.1\n"
                % ("TRUE" if is_ca else "FALSE"))
    signer = ["-signkey", path + ".key"]
    if issuer:
        parent = os.path.join(directory, issuer)
        signer = ["-CA", parent + ".crt", "-CAkey", parent + ".key", "-CAcreateserial"]
    openssl("x509", "-req", "-sha384", "-days", "2", "-in", path + ".csr", "-extfile", path + ".ext",
            *signer, "-out", path + ".crt")


def make_chain(directory):
    make_cert(directory, "root", "secp384r1", None, True)
    make_cert(directory, "mid1", "secp384r1", "root", True)
    make_cert(directory, "mid2", "secp384r1", "mid1", True)
    make_cert(directory, "leaf", "prime256v1", "mid2", False)
    chain = os.path.join(directory, "chain.pem")
    with open(chain, "wb") as out:
        for name in ("leaf", "mid2", "mid1"):
            with open(os.path.join(directory, name + ".crt"), "rb") as f:
                out.write(f.read())
    return chain, os.path.join(directory, "leaf.key"), os.path.join(directory, "root.crt")


def serve_connection(conn, context):
    try:
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if context:
            conn = context.wrap_socket(conn, server_side=True)
        reader = conn.makefile("rb")
        while reader.readline():
            length = 0
            while True:
                line = reader.readline()
                if line in (b"\r\n", b""):
                    break
                if line.lower().startswith(b"content-length:"):
                    length = int(line.split(b":")[1])
            reader.read(length)
            conn.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
    except OSError:
        pass
    finally:
        conn.close()


def listen(context):
    listener = socket.create_server(("127.0.0.1", 0), backlog=64)

    def accept_loop():
        while True:
            conn, _ = listener.accept()
            threading.Thread(target=serve_connection, args=(conn, context), daemon=True).start()

    threading.Thread(target=accept_loop, daemon=True).start()
    return listener.getsockname()[1]


def main():
    with tempfile.TemporaryDirectory() as directory:
        try:
            chain, key, root = make_chain(directory)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(chain, key)
            context.num_tickets = 0
            https, http = listen(context), listen(None)
        except (OSError, subprocess.CalledProcessError) as error:
            print("INCONCLUSIVE: could not set up the servers: %s" % error)
            return 2
        return subprocess.run([sys.argv[1], "https://127.0.0.1:%d/" % https,
                               "http://127.0.0.1:%d/" % http, root]).returncode


if __name__ == "__main__":
    sys.exit(main())
