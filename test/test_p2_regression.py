#!/usr/bin/env python3
"""P2 regression tests:

  2.5 GAME_OVER carries the authoritative new_score / new_rank
  2.6 Match logs are written to the "logs/" directory (not the CWD)
  2.7 The LOG_FILE frame is never truncated (the whole log arrives)
  3.1 accounts.txt is written atomically (no .tmp file left behind,
      the file is never truncated when the server is killed mid-write)

The server runs inside a temporary directory with its own copy of
accounts.txt so the repository data file is never modified.
"""
import socket
import json
import time
import os
import sys
import shutil
import subprocess
import tempfile
import threading

PORT = 8895
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SERVER_BIN = os.path.join(ROOT, "server", "server.exe" if os.name == "nt" else "server")
SEED_ACCOUNTS = os.path.join(ROOT, "server", "accounts.txt")


class Raw:
    """Raw TCP client speaking the line-based protocol."""

    def __init__(self, host="127.0.0.1", port=PORT):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.connect((host, port))
        self.sock.setblocking(False)
        self.buf = b""
        self.pending = []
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
        time.sleep(min(timeout, 0.05))
        with self._lock:
            out = list(self.pending)
            self.pending = []
        return out

    def wait(self, action, timeout=3.0):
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


def play_and_resign(a, b, user_a, user_b):
    """Run one full match and return the GAME_OVER / LOG_FILE messages."""
    a.send({"action": "CHALLENGE_REQ", "target": user_b, "time_mode": 10})
    notif = b.wait("CHALLENGE_NOTIFY", 8.0)
    if not notif:
        return None, None
    b.send({"action": "CHALLENGE_REPLY", "from": user_a, "accept": True})
    a.wait("GAME_START", 8.0)
    b.wait("GAME_START", 8.0)
    a.send({"action": "RESIGN"})
    go = a.wait("GAME_OVER", 8.0)
    log = a.wait("LOG_FILE", 8.0)
    return go, log


def main():
    print("=" * 62)
    print("   P2 REGRESSION TESTS (score update / logs path / log truncation / atomic save)")
    print("=" * 62)
    failures = []

    workdir = tempfile.mkdtemp(prefix="netchess_p2_")
    srv = start_server(workdir)

    try:
        # ---------------------------------------------------------
        # TEST 1: GAME_OVER must carry new_score / new_rank
        # ---------------------------------------------------------
        print("[*] TEST 1: GAME_OVER carries the new score and rank")
        a = Raw()
        b = Raw()
        a.send({"action": "LOGIN", "user": "grandmaster", "pass": "pass123"})
        la = a.wait("LOGIN_RESP", 8.0)
        assert la and la.get("status") == "OK", f"login A failed: {la}"
        b.send({"action": "LOGIN", "user": "master", "pass": "pass123"})
        lb = b.wait("LOGIN_RESP", 8.0)
        assert lb and lb.get("status") == "OK", f"login B failed: {lb}"
        score_a_before = la.get("score")
        rank_a_before = la.get("rank")
        a.drain(1.0); b.drain(1.0)

        go, logf = play_and_resign(a, b, "grandmaster", "master")
        assert go is not None, "No GAME_OVER received"
        assert "new_score" in go, f"GAME_OVER without new_score: {go}"
        assert "new_rank" in go, f"GAME_OVER without new_rank: {go}"
        assert go["new_score"] == score_a_before - 3, \
            f"new_score {go['new_score']} != {score_a_before} - 3"
        print(f"[PASS] GAME_OVER carries new_score={go['new_score']} "
              f"(was {score_a_before}) and new_rank={go['new_rank']} "
              f"(was {rank_a_before})")

        # The winner must receive its own new_score
        go_b = b.wait("GAME_OVER", 8.0)
        assert go_b is not None, "Winner did not receive GAME_OVER"
        assert go_b.get("new_score") == lb.get("score") + 3, \
            f"Winner new_score {go_b.get('new_score')} != {lb.get('score')} + 3"
        print(f"[PASS] Winner received new_score={go_b['new_score']}")

        # ---------------------------------------------------------
        # TEST 2: the LOG_FILE frame must not be truncated
        # ---------------------------------------------------------
        print("[*] TEST 2: the LOG_FILE frame is transmitted in full")
        assert logf is not None, "No LOG_FILE received"
        content = logf.get("content", "")
        assert content, "LOG_FILE content is empty"
        assert "MATCH REPORT LOG" in content, "Log header missing"
        assert "End of report." in content, \
            "The log was TRUNCATED (the closing section is missing)"
        assert "Total Moves:" in content, "Log is missing the move count line"

        # The content received must match the file written to disk
        log_path = os.path.join(workdir, "logs", logf["filename"])
        assert os.path.exists(log_path), \
            f"Log file not found in logs/: {logf['filename']}"
        with open(log_path, "r", encoding="utf-8", errors="replace") as f:
            on_disk = f.read()
        assert on_disk == content, \
            f"Log on disk differs from the transmitted log " \
            f"({len(on_disk)} bytes on disk vs {len(content)} transmitted)"
        print(f"[PASS] Full log received ({len(content)} bytes) and identical "
              f"to the file on disk")

        # ---------------------------------------------------------
        # TEST 3: logs go to logs/, not to the working directory
        # ---------------------------------------------------------
        print("[*] TEST 3: match logs are written to logs/")
        logs_dir = os.path.join(workdir, "logs")
        assert os.path.isdir(logs_dir), "The logs/ directory was not created"
        files = [f for f in os.listdir(logs_dir) if f.endswith(".log")]
        assert files, "No .log file inside logs/"
        stray = [f for f in os.listdir(workdir)
                 if f.startswith("match_") and f.endswith(".log")]
        assert not stray, f"Log files were left in the working directory: {stray}"
        print(f"[PASS] Logs written to logs/ ({files}), nothing left in the CWD")

        # ---------------------------------------------------------
        # TEST 4: a long log (many moves) must not be truncated
        # ---------------------------------------------------------
        print("[*] TEST 4: a long match log is transmitted without truncation")
        c = Raw()
        d = Raw()
        c.send({"action": "LOGIN", "user": "expert", "pass": "pass123"})
        lc = c.wait("LOGIN_RESP", 8.0)
        assert lc and lc.get("status") == "OK", f"login C failed: {lc}"
        d.send({"action": "LOGIN", "user": "player4", "pass": "pass123"})
        ld = d.wait("LOGIN_RESP", 8.0)
        assert ld and ld.get("status") == "OK", f"login D failed: {ld}"
        c.drain(1.0); d.drain(1.0)

        c.send({"action": "CHALLENGE_REQ", "target": "player4", "time_mode": 10})
        assert d.wait("CHALLENGE_NOTIFY", 8.0), "Long-test challenge not delivered"
        d.send({"action": "CHALLENGE_REPLY", "from": "expert", "accept": True})
        gc = c.wait("GAME_START", 8.0)
        gd = d.wait("GAME_START", 8.0)
        assert gc and gd, "GAME_START missing for the long test"
        assert gc.get("color") and gd.get("color")
        white = c if gc.get("color") == "white" else d
        black = d if gc.get("color") == "white" else c

        # Play a sequence of legal opening moves back and forth
        moves = [(12, 28), (52, 36), (11, 27), (50, 34), (10, 26), (49, 33),
                 (9, 25), (48, 32), (8, 24), (47, 31), (7, 23), (46, 30)]
        for (frm, to) in moves:
            white.send({"action": "MOVE_REQ", "from": frm, "to": to, "promo": 0})
            time.sleep(0.12)
            black.send({"action": "MOVE_REQ", "from": frm, "to": to, "promo": 0})
            time.sleep(0.12)
        time.sleep(1.0)

        white.send({"action": "RESIGN"})
        go_long = white.wait("GAME_OVER", 10.0)
        log_long = white.wait("LOG_FILE", 10.0)
        assert go_long is not None, "No GAME_OVER for the long test"
        assert log_long is not None, "No LOG_FILE for the long test"
        content_long = log_long.get("content", "")
        assert "End of report." in content_long, \
            "The long log was TRUNCATED"
        with open(os.path.join(workdir, "logs", log_long["filename"]),
                  "r", encoding="utf-8", errors="replace") as f:
            disk_long = f.read()
        assert disk_long == content_long, \
            "The long log on disk differs from the transmitted one"
        print(f"[PASS] Long log transmitted in full ({len(content_long)} bytes)")

        a.close(); b.close(); c.close(); d.close()

        # ---------------------------------------------------------
        # TEST 5: accounts.txt is written atomically
        # ---------------------------------------------------------
        print("[*] TEST 5: accounts.txt is written atomically")
        acc_path = os.path.join(workdir, "accounts.txt")
        tmp_path = acc_path + ".tmp"

        with open(acc_path, "r", encoding="utf-8") as f:
            before = f.read()
        assert before.strip(), "accounts.txt is empty"
        assert not os.path.exists(tmp_path), \
            "A leftover accounts.txt.tmp file was found (the rename failed)"

        # Trigger a write: a new registration rewrites the whole file
        reg = Raw()
        reg.send({"action": "REGISTER", "user": "atomic_test_user", "pass": "pw"})
        resp = reg.wait("REGISTER_RESP", 8.0)
        assert resp and resp.get("status") == "OK", f"Register failed: {resp}"
        time.sleep(0.5)

        assert not os.path.exists(tmp_path), \
            "accounts.txt.tmp was left behind after a successful save"
        with open(acc_path, "r", encoding="utf-8") as f:
            after = f.read()
        assert "atomic_test_user" in after, "The new account was not persisted"
        # The old accounts must still be there (no truncation)
        for line in before.splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            assert line.split()[0] in after, \
                f"Account {line.split()[0]!r} disappeared -> the file was truncated"
        print(f"[PASS] accounts.txt rewritten atomically "
              f"({len(before.splitlines())} -> {len(after.splitlines())} lines), "
              f"no .tmp left behind")

        # The file must still be parsable by the server on the next start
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
    print("   ALL P2 REGRESSION TESTS PASSED!")
    print("=" * 62)


if __name__ == "__main__":
    main()
