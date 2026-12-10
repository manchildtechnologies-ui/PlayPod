#!/usr/bin/env python3
"""Start Play Pod on a PS5 whose ELF loader is listening: python3 start-playpod.py <PS5 IP address>"""
import ipaddress
import socket
import sys
import time
from urllib.parse import quote

FOLDER = "/user/data/playpod/"


def launch(host, name):
    target = "/?uri=" + quote(f"file:{FOLDER}{name}?pipe=0", safe="")
    with socket.create_connection((host, 9021), timeout=8) as sock:
        sock.settimeout(8)
        sock.sendall(f"GET {target} HTTP/1.1\r\nHost: {host}\r\nConnection: close\r\n\r\n".encode())
        reply = b""
        try:
            while len(reply) < 4096:
                part = sock.recv(1024)
                if not part:
                    break
                reply += part
        except socket.timeout:
            pass
    if not reply.startswith(b"HTTP/1.1 200 ") or b"Error spawning payload" in reply:
        sys.exit(f"The ELF loader could not start {name}. Is it in {FOLDER}?")


def main():
    try:
        host = str(ipaddress.IPv4Address(sys.argv[1]))
    except (IndexError, ValueError):
        sys.exit("Usage: python3 start-playpod.py <PS5 IP address>")
    try:
        print("Starting the player...")
        launch(host, "vintendo-musicd.elf")
        time.sleep(6)  # the card connects to it
        print("Starting the card...")
        launch(host, "vintendo-shellui-service.elf")
    except OSError as error:
        sys.exit(f"Could not reach the ELF loader on {host}:9021 ({error})")
    print("Started. On the PS5, hold L3 + R3 to open Play Pod.")


if __name__ == "__main__":
    main()
