#!/usr/bin/env python3
"""P1 regression tests:

  1. Insufficient material -> Draw (K vs K, K+N vs K, K+B vs K)
  2. Username / password validation (whitespace, quotes, control chars)
  3. Challenge state machine (USER_STATE_CHALLENGING): no double challenge,
     no reply to a wrong challenger, timeout releases both sides
  4. Client-side XSS: the UI must not inject usernames as raw HTML

The server runs inside a temporary directory with its own copy of
accounts.txt so the repository data file is never modified.
"""
import socket
import json
import time
import os
import sys
import shutil
import re
import subprocess
import tempfile
import threading

PORT = 8896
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

    def wait_any(self, actions, timeout=3.0):
        end = time.time() + timeout
        while time.time() < end:
            with self._lock:
                for i, m in enumerate(self.pending):
                    if m.get("action") in actions:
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


# ------------------------------------------------------------------
# Engine-level test: insufficient material
# ------------------------------------------------------------------
def run_engine_material_tests():
    """Compile a tiny C driver against the chess engine and check the
    insufficient-material verdict for the classic dead positions."""
    src = os.path.join(ROOT, "server", "src")
    inc = os.path.join(ROOT, "server", "include")
    workdir = tempfile.mkdtemp(prefix="netchess_engine_")
    driver = os.path.join(workdir, "driver.c")
    exe = os.path.join(workdir, "driver")

    with open(driver, "w") as f:
        f.write(r'''
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "chess_engine.h"

/* Squares (0 = a1 .. 63 = h8):
     0=a1  1=b1  2=c1  3=d1  4=e1  5=f1  6=g1  7=h1
    56=a8 57=b8 58=c8 59=d8 60=e8 61=f8 62=g8 63=h8
   Piece codes: 6=KING 5=QUEEN 4=ROOK 3=BISHOP 2=KNIGHT 1=PAWN
   (black pieces use the negative codes) */
typedef struct { int sq; int code; } Piece;

static ChessBoard board_of(Piece *w, int nw, Piece *b, int nb) {
    ChessBoard bd;
    memset(&bd, 0, sizeof(bd));
    bd.turn = COLOR_WHITE;
    bd.en_passant = -1;
    bd.fullmove_number = 1;
    for (int i = 0; i < nw; i++) bd.squares[w[i].sq] = (int8_t)w[i].code;
    for (int i = 0; i < nb; i++) bd.squares[b[i].sq] = (int8_t)b[i].code;
    return bd;
}

int main(void) {
    struct Case {
        const char *name;
        Piece w[4]; int nw;
        Piece b[4]; int nb;
        int expect;
    } cases[] = {
        /* K vs K : Ke1 vs Ke8 */
        {"K vs K",              {{4,6},{0,0},{0,0},{0,0}}, 1,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_DRAW},
        /* K+N vs K : Ke1, Nb1 vs Ke8 */
        {"K+N vs K",            {{4,6},{1,2},{0,0},{0,0}}, 2,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_DRAW},
        /* K+B vs K : Ke1, Bd1 vs Ke8 */
        {"K+B vs K",            {{4,6},{3,3},{0,0},{0,0}}, 2,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_DRAW},
        /* K+B vs K+B, bishops on the SAME colour squares:
           Bd1 (dark: 0+3=3) and Ba8 (dark: 7+0=7) */
        {"K+B vs K+B (same)",   {{4,6},{3,3},{0,0},{0,0}}, 2,
                            {{60,-6},{56,-3},{0,0},{0,0}}, 2, GAME_RESULT_DRAW},
        /* K+B vs K+B, bishops on OPPOSITE colours:
           Bd1 (dark) and Bd8 (light: 7+3=10) */
        {"K+B vs K+B (opposite)",{{4,6},{3,3},{0,0},{0,0}}, 2,
                            {{60,-6},{59,-3},{0,0},{0,0}}, 2, GAME_RESULT_ONGOING},
        /* K+N vs K+N */
        {"K+N vs K+N",          {{4,6},{1,2},{0,0},{0,0}}, 2,
                            {{60,-6},{60+0,-2},{0,0},{0,0}}, 2, GAME_RESULT_ONGOING},
        /* K+P vs K */
        {"K+P vs K",            {{4,6},{2,1},{0,0},{0,0}}, 2,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_ONGOING},
        /* K+R vs K */
        {"K+R vs K",            {{4,6},{0,4},{0,0},{0,0}}, 2,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_ONGOING},
        /* K+N+N vs K */
        {"K+N+N vs K",          {{4,6},{1,2},{2,2},{0,0}}, 3,
                            {{60,-6},{0,0},{0,0},{0,0}}, 1, GAME_RESULT_ONGOING},
    };

    int failures = 0;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ChessBoard bd = board_of(cases[i].w, cases[i].nw, cases[i].b, cases[i].nb);
        bool in_check = false;
        char reason[128] = {0};
        GameResult res = chess_evaluate_status(&bd, &in_check, reason, sizeof(reason));
        if (res != cases[i].expect) {
            printf("[FAIL] %-22s expected %d got %d (%s)\n",
                   cases[i].name, cases[i].expect, res, reason);
            failures++;
        } else {
            printf("[PASS] %-22s -> %s\n", cases[i].name,
                   reason[0] ? reason : "(game continues)");
        }
    }
    return failures;
}
''')

    if os.name == "nt":
        cmd = ['gcc', '-O2', '-I', inc, driver,
               os.path.join(src, "chess_engine.c"), '-o', exe + '.exe']
    else:
        cmd = ['gcc', '-O2', '-I', inc, driver,
               os.path.join(src, "chess_engine.c"), '-o', exe]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        print("[ERROR] engine driver compile failed:")
        print(r.stderr)
        shutil.rmtree(workdir, ignore_errors=True)
        return 1

    exe_path = exe + '.exe' if os.name == "nt" else exe
    r = subprocess.run([exe_path], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.stderr.strip():
        print(r.stderr.strip())
    shutil.rmtree(workdir, ignore_errors=True)
    return r.returncode


# ------------------------------------------------------------------
# Static analysis of the client UI (XSS)
# ------------------------------------------------------------------
def run_xss_static_test():
    """The lobby list must not build rows with innerHTML + user data."""
    ui = os.path.join(ROOT, "client", "ui", "app.js")
    with open(ui, "r", encoding="utf-8") as f:
        src = f.read()

    failures = []

    # 1. no inline onclick handler with a username injected
    if re.search(r'onclick\s*=\s*["\'][^"\']*\+?\s*\$\{', src):
        failures.append("inline onclick handler interpolates a variable (XSS risk)")

    # 2. no template literal embedding a username into innerHTML
    for m in re.finditer(r'innerHTML\s*=\s*`([^`]*)`', src):
        body = m.group(1)
        if '${' in body:
            failures.append(f"innerHTML template literal interpolates data: {body.strip()[:60]}")

    # 3. the two known dangerous renderers must use textContent
    for fn in ("renderIdleList",):
        idx = src.find(f"function {fn}(")
        if idx < 0:
            failures.append(f"{fn}() not found")
            continue
        body = src[idx:idx + 4000]
        # cut at the next top-level function
        nxt = body.find("\nfunction ", 10)
        if nxt > 0:
            body = body[:nxt]
        if "textContent" not in body:
            failures.append(f"{fn}() does not use textContent (likely innerHTML XSS)")

    if failures:
        for f in failures:
            print(f"[FAIL] {f}")
        return 1
    print("[PASS] No innerHTML/onclick injection of untrusted names in app.js")
    return 0


def main():
    print("=" * 62)
    print("   P1 REGRESSION TESTS (material / validation / challenge / XSS)")
    print("=" * 62)
    failures = []

    # ---------------------------------------------------------
    # TEST 0: static checks (no server needed)
    # ---------------------------------------------------------
    print("[*] TEST 0: client-side XSS static analysis")
    if run_xss_static_test() != 0:
        failures.append("XSS static analysis failed")

    # ---------------------------------------------------------
    # TEST 1: insufficient material
    # ---------------------------------------------------------
    print("[*] TEST 1: insufficient material detection")
    if run_engine_material_tests() != 0:
        failures.append("insufficient material detection failed")

    # ---------------------------------------------------------
    # TEST 2/3: server behaviour
    # ---------------------------------------------------------
    workdir = tempfile.mkdtemp(prefix="netchess_p1_")
    srv = start_server(workdir)

    try:
        # ---------------------------------------------------------
        # TEST 2: username / password validation
        # ---------------------------------------------------------
        print("[*] TEST 2: username and password validation")
        reg = Raw()
        bad_usernames = [
            "has space",
            "has\ttab",
            'has"quote',
            "has'squote",
            "has\nnewline",
            "has<angle>",
            "",
        ]
        for i, name in enumerate(bad_usernames):
            reg.send({"action": "REGISTER", "user": name, "pass": "validpass"})
            resp = reg.wait("REGISTER_RESP", 5.0)
            assert resp is not None, f"No REGISTER_RESP for bad username #{i}"
            assert resp.get("status") == "ERROR", \
                f"Bad username {name!r} was accepted: {resp}"

        reg.send({"action": "REGISTER", "user": "bad pass", "pass": "with space"})
        resp = reg.wait("REGISTER_RESP", 5.0)
        assert resp and resp.get("status") == "ERROR", "Password with a space was accepted"

        reg.send({"action": "REGISTER", "user": "ok_user_1", "pass": "okpass"})
        resp = reg.wait("REGISTER_RESP", 5.0)
        assert resp and resp.get("status") == "OK", f"Valid registration rejected: {resp}"
        print("[PASS] Invalid usernames/passwords rejected, valid one accepted")

        # The accounts file must still be parsable (one record per line)
        acc_path = os.path.join(workdir, "accounts.txt")
        with open(acc_path, "r", encoding="utf-8", errors="replace") as f:
            lines = [l for l in f.read().splitlines() if l.strip()]
        assert len(lines) >= 1, "accounts.txt is empty"
        for l in lines:
            assert len(l.split()) >= 3, f"Corrupted accounts.txt line: {l!r}"
        print(f"[PASS] accounts.txt still parsable ({len(lines)} records)")

        # ---------------------------------------------------------
        # TEST 3: challenge state machine
        # ---------------------------------------------------------
        print("[*] TEST 3: challenge state machine")

        # Two accounts with close ranks: register a batch so we can pick.
        for i in range(12):
            reg.send({"action": "REGISTER", "user": f"p1_player_{i}", "pass": "pw"})
        time.sleep(1.5)
        reg.drain(1.0)

        a = Raw()
        b = Raw()
        c = Raw()
        a.send({"action": "LOGIN", "user": "p1_player_0", "pass": "pw"})
        la = a.wait("LOGIN_RESP", 8.0)
        assert la and la.get("status") == "OK", f"login A failed: {la}"
        b.send({"action": "LOGIN", "user": "p1_player_1", "pass": "pw"})
        lb = b.wait("LOGIN_RESP", 8.0)
        assert lb and lb.get("status") == "OK", f"login B failed: {lb}"
        c.send({"action": "LOGIN", "user": "p1_player_2", "pass": "pw"})
        lc = c.wait("LOGIN_RESP", 8.0)
        assert lc and lc.get("status") == "OK", f"login C failed: {lc}"
        print(f"[PASS] Three players logged in (ranks {la.get('rank')}, "
              f"{lb.get('rank')}, {lc.get('rank')})")
        a.drain(1.0); b.drain(1.0); c.drain(1.0)

        # 3a. a second challenge while one is pending must be refused
        a.send({"action": "CHALLENGE_REQ", "target": "p1_player_1", "time_mode": 10})
        notif = b.wait("CHALLENGE_NOTIFY", 8.0)
        assert notif, "B did not receive the challenge from A"
        ack = a.wait("CHALLENGE_SENT", 8.0)
        assert ack, "A did not receive the CHALLENGE_SENT acknowledgement"
        print("[PASS] Challenge forwarded and acknowledged (CHALLENGE_SENT)")

        a.send({"action": "CHALLENGE_REQ", "target": "p1_player_2", "time_mode": 10})
        err = a.wait_any({"CHALLENGE_ERR"}, 8.0)
        assert err is not None, "A could send a second challenge while one was pending"
        print("[PASS] Second concurrent challenge refused (state machine works)")

        # 3b. a reply from the wrong challenger must be refused
        c.send({"action": "CHALLENGE_REPLY", "from": "p1_player_2", "accept": True})
        err = c.wait_any({"CHALLENGE_ERR"}, 8.0)
        assert err is not None, "A reply from a non-pending challenger was accepted"
        print("[PASS] Reply from a wrong/unrelated challenger refused")

        # 3c. B accepts -> match starts
        b.send({"action": "CHALLENGE_REPLY", "from": "p1_player_0", "accept": True})
        sa = a.wait("GAME_START", 8.0)
        sb = b.wait("GAME_START", 8.0)
        assert sa and sb, "GAME_START not received by both players"
        print("[PASS] Match started after a valid accept")

        a.send({"action": "RESIGN"})
        a.wait("GAME_OVER", 8.0)
        b.wait("GAME_OVER", 8.0)
        time.sleep(0.5)
        a.drain(1.0); b.drain(1.0); c.drain(1.0)

        # 3d. challenge timeout: A challenges B, B never answers.
        #      Both must be released back to IDLE.
        #      Use a fresh pair: after the resigned match the scores/rank of
        #      the players have shifted and they may no longer be within
        #      the +/-10 rank window.
        for i in range(4):
            reg.send({"action": "REGISTER", "user": f"p1_to_{i}", "pass": "pw"})
        time.sleep(1.5)
        reg.drain(1.0)

        d = Raw()
        e = Raw()
        d.send({"action": "LOGIN", "user": "p1_to_0", "pass": "pw"})
        ld = d.wait("LOGIN_RESP", 8.0)
        assert ld and ld.get("status") == "OK", f"login D failed: {ld}"
        e.send({"action": "LOGIN", "user": "p1_to_1", "pass": "pw"})
        le = e.wait("LOGIN_RESP", 8.0)
        assert le and le.get("status") == "OK", f"login E failed: {le}"
        d.drain(1.0); e.drain(1.0)

        d.send({"action": "CHALLENGE_REQ", "target": "p1_to_1", "time_mode": 10})
        notif = e.wait("CHALLENGE_NOTIFY", 8.0)
        assert notif, "Timeout-test challenge was not delivered"
        print("[*] Waiting 35s for the challenge timeout to fire...")
        expired = d.wait_any({"CHALLENGE_ERR"}, 45.0)
        assert expired is not None, "The pending challenge never expired"
        print(f"[PASS] Pending challenge expired: {expired.get('msg')}")

        # Both players must be able to start a new challenge again
        time.sleep(1.0)
        d.drain(1.0); e.drain(1.0)
        d.send({"action": "CHALLENGE_REQ", "target": "p1_to_1", "time_mode": 10})
        notif = e.wait("CHALLENGE_NOTIFY", 8.0)
        assert notif, "A could not challenge again after the timeout"
        print("[PASS] Both players released back to IDLE after the timeout")

        d.close(); e.close()
        a.close(); b.close(); c.close(); reg.close()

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
    print("   ALL P1 REGRESSION TESTS PASSED!")
    print("=" * 62)


if __name__ == "__main__":
    main()
