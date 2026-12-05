#!/usr/bin/env python3
"""P0 regression tests: IDLE_LIST overflow, heartbeat, KICKED room cleanup.

The server is started inside a temporary directory with its own copy of
accounts.txt so the repository data file is never modified by the tests.
"""
import socket
import json
import time
import subprocess
import os
import sys
import shutil
import tempfile
import threading

PORT = 8897
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SERVER_BIN = os.path.join(ROOT, "server", "server.exe" if os.name == "nt" else "server")
SEED_ACCOUNTS = os.path.join(ROOT, "server", "accounts.txt")


class Raw:
    """Raw TCP client speaking the line-based protocol.

    A background reader thread continuously drains the socket (like a real
    browser client does) and answers server heartbeats, so the server never
    blocks on a full send buffer.
    """

    def __init__(self, host="127.0.0.1", port=PORT):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.connect((host, port))
        self.sock.setblocking(False)
        self.buf = b""
        self.pending = []      # messages received but not consumed yet
        self._lock = threading.Lock()
        self._alive = True
        threading.Thread(target=self._reader_loop, daemon=True).start()

    def _reader_loop(self):
        while self._alive:
            try:
                chunk = self.sock.recv(8192)
                if not chunk:
                    break
                with self._lock:
                    self.buf += chunk
                    while b"\n" in self.buf:
                        line, self.buf = self.buf.split(b"\n", 1)
                        line = line.strip()
                        if not line:
                            continue
                        try:
                            msg = json.loads(line)
                        except json.JSONDecodeError:
                            continue
                        if msg.get("action") == "PING":
                            self.send({"action": "PONG"})
                        self.pending.append(msg)
            except (BlockingIOError, socket.error):
                time.sleep(0.02)
                continue
            except Exception:
                break

    def send(self, obj):
        try:
            self.sock.sendall((json.dumps(obj) + "\n").encode())
        except Exception:
            pass

    def drain(self, timeout=1.0):
        """Return the messages received so far (kept for later use)."""
        time.sleep(min(timeout, 0.05))
        with self._lock:
            out = list(self.pending)
            self.pending = []
        return out

    def wait(self, action, timeout=3.0):
        """Wait for a specific action, keeping any other message for later."""
        end = time.time() + timeout
        while time.time() < end:
            with self._lock:
                for i, m in enumerate(self.pending):
                    if m.get("action") == action:
                        return self.pending.pop(i)
            time.sleep(0.02)
        return None

    def close(self):
        self._alive = False
        try:
            self.sock.close()
        except Exception:
            pass


def start_server(workdir):
    """Start the server inside workdir with an isolated accounts.txt."""
    if not os.path.exists(SERVER_BIN):
        src = os.path.join(ROOT, "server")
        cmd = ('gcc -O2 -Wall -Iinclude src/*.c -o server.exe -lws2_32' if os.name == "nt"
               else 'gcc -O2 -Wall -Iinclude src/*.c -o server -lpthread')
        subprocess.run(cmd, shell=True, cwd=src, check=True)

    shutil.copy(SERVER_BIN, os.path.join(workdir, os.path.basename(SERVER_BIN)))
    shutil.copy(SEED_ACCOUNTS, os.path.join(workdir, "accounts.txt"))

    exe = os.path.join(workdir, os.path.basename(SERVER_BIN))
    p = subprocess.Popen([exe, str(PORT)], cwd=workdir,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.2)
    return p


def main():
    print("=" * 62)
    print("   P0 REGRESSION TESTS (overflow / heartbeat / kick cleanup)")
    print("=" * 62)

    workdir = tempfile.mkdtemp(prefix="netchess_p0_")
    srv = start_server(workdir)
    failures = []

    try:
        # ---------------------------------------------------------
        # TEST 1: register many accounts -> IDLE_LIST must not overflow
        # ---------------------------------------------------------
        print("[*] TEST 1: register 240 accounts, then request IDLE_LIST")
        reg = Raw()
        for i in range(240):
            reg.send({"action": "REGISTER", "user": f"stress_{i}", "pass": "p"})
        time.sleep(2.5)
        reg.drain(2.0)
        print("[PASS] Registered 240 accounts without crashing the server")

        reg.send({"action": "LOGIN", "user": "stress_0", "pass": "p"})
        login = reg.wait("LOGIN_RESP", 8.0)
        assert login and login.get("status") == "OK", f"login failed: {login}"
        print("[PASS] Logged in after mass registration (server still alive)")

        reg.send({"action": "IDLE_LIST_REQ"})
        idle = reg.wait("IDLE_LIST", 15.0)
        assert idle is not None, "No IDLE_LIST received -> server likely crashed"
        players = idle.get("players", [])
        print(f"[PASS] IDLE_LIST returned {len(players)} players (no crash, no heap overflow)")

        reg.send({"action": "IDLE_LIST_REQ"})
        idle2 = reg.wait("IDLE_LIST", 15.0)
        assert idle2 is not None, "Server stopped responding after large IDLE_LIST"
        print("[PASS] Server still responsive after large IDLE_LIST")

        # Keep the player list around: we need two close-ranked accounts
        # for the matchmaking test below.
        by_rank = sorted(players, key=lambda p: p.get("rank", 9999))
        pair = None
        for i in range(len(by_rank) - 1):
            u1, u2 = by_rank[i], by_rank[i + 1]
            if abs(u1.get("rank", 0) - u2.get("rank", 0)) <= 10:
                pair = (u1, u2)
                break
        assert pair, "No two accounts within +/-10 rank for the matchmaking test"
        user_a, user_b = pair[0]["user"], pair[1]["user"]
        print(f"[*] Matchmaking test pair: {user_a} (rank {pair[0]['rank']}) "
              f"vs {user_b} (rank {pair[1]['rank']})")

        # ---------------------------------------------------------
        # TEST 2: heartbeat -> server sends PING, answers client PING
        # ---------------------------------------------------------
        print("[*] TEST 2: verify heartbeat PING/PONG round trip")
        hb = Raw()
        hb.send({"action": "LOGIN", "user": "stress_1", "pass": "p"})
        hb.wait("LOGIN_RESP", 8.0)
        hb.drain(1.0)
        ping = None
        end = time.time() + 40
        while time.time() < end and ping is None:
            for m in hb.drain(1.0):
                if m.get("action") == "PING":
                    ping = m
                    break
        assert ping is not None, "No PING received -> server heartbeat not implemented"
        print("[PASS] Server sent a heartbeat PING (client auto-replied PONG)")

        hb.send({"action": "PING"})
        pong = hb.wait("PONG", 8.0)
        assert pong is not None, "Server did not answer client PING with PONG"
        print("[PASS] Server answered client PING with PONG")
        hb.close()

        # ---------------------------------------------------------
        # TEST 3: KICKED during an active match must close the room
        # ---------------------------------------------------------
        print("[*] TEST 3: duplicate login during a match must end the match")
        a = Raw()
        b = Raw()
        a.send({"action": "LOGIN", "user": user_a, "pass": "pass123"})
        la = a.wait("LOGIN_RESP", 8.0)
        assert la and la.get("status") == "OK", f"login {user_a} failed: {la}"
        b.send({"action": "LOGIN", "user": user_b, "pass": "pass123"})
        lb = b.wait("LOGIN_RESP", 8.0)
        assert lb and lb.get("status") == "OK", f"login {user_b} failed: {lb}"
        print(f"[PASS] Both players logged in ({user_a} rank {la.get('rank')}, "
              f"{user_b} rank {lb.get('rank')})")
        a.drain(1.0)
        b.drain(1.0)

        a.send({"action": "CHALLENGE_REQ", "target": user_b, "time_mode": 10})
        notif = b.wait("CHALLENGE_NOTIFY", 8.0)
        assert notif, f"No CHALLENGE_NOTIFY received for {user_a} -> {user_b}"
        print(f"[PASS] {user_b} received the challenge from {user_a}")

        b.send({"action": "CHALLENGE_REPLY", "from": user_a, "accept": True})
        start_a = a.wait("GAME_START", 8.0)
        start_b = b.wait("GAME_START", 8.0)
        assert start_a and start_b, "GAME_START not received by both players"
        print("[PASS] Match started")

        # Log in from a THIRD device as user_a -> kicks the old session mid-match
        c = Raw()
        c.send({"action": "LOGIN", "user": user_a, "pass": "pass123"})
        lc = c.wait("LOGIN_RESP", 8.0)
        assert lc and lc.get("status") == "OK", f"third login failed: {lc}"
        print("[PASS] Third device logged in as the same account")

        kicked = None
        end = time.time() + 10
        while time.time() < end and kicked is None:
            for m in a.drain(0.5):
                if m.get("action") == "KICKED":
                    kicked = m
        assert kicked is not None, "Old session did not receive KICKED"
        print("[PASS] Old session received KICKED while in a match")

        # The opponent must get GAME_OVER instead of waiting for the clock
        over = b.wait("GAME_OVER", 12.0)
        assert over is not None, \
            "Opponent did NOT receive GAME_OVER -> match room was left dangling"
        print(f"[PASS] Opponent received GAME_OVER: {over.get('reason')}")

        logf = b.wait("LOG_FILE", 8.0)
        assert logf is not None, "No LOG_FILE transferred to the opponent"
        print("[PASS] Match log transferred to the remaining player")

        a.close()
        b.close()
        c.close()
        reg.close()

    except AssertionError as e:
        print(f"[FAIL] {e}")
        failures.append(str(e))
    except Exception as e:
        print(f"[ERROR] {type(e).__name__}: {e}")
        failures.append(str(e))
    finally:
        srv.terminate()
        try:
            srv.wait(timeout=5)
        except Exception:
            srv.kill()
        shutil.rmtree(workdir, ignore_errors=True)

    print("=" * 62)
    if failures:
        print(f"   {len(failures)} TEST(S) FAILED")
        for f in failures:
            print(f"   - {f}")
        print("=" * 62)
        sys.exit(1)
    print("   ALL P0 REGRESSION TESTS PASSED!")
    print("=" * 62)


if __name__ == "__main__":
    main()
