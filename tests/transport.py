"""Bounded smoke test of the shipped executable using the game's wire format."""
import base64
from functools import partial
import json
from pathlib import Path
import socket
import subprocess
import sys
import time
import zlib

from backend import HOST, ROOT, backend, check, free_port

PAGE = 3584


def request(peer, session, rid, op, page_size=PAGE, **args):
    data = base64.b64encode(zlib.compress(json.dumps(dict(op=op, **args)).encode())).decode()
    pages = (len(data) + page_size - 1) // page_size
    tag = dict(v=1, player=1, session=session, request=rid, locale="en")

    def packet(**fields):
        wire = json.dumps(dict(**tag, **fields), separators=(",", ":")).encode()
        check(len(wire) <= 4096, "request page too large")
        peer.send(wire)
        answer = json.loads(peer.recv(4096))
        check(all(answer.get(k) == tag[k] for k in ("v", "player", "session", "request")), "unexpected envelope")
        check("error" not in answer, str(answer.get("error")))
        return answer

    for i in range(pages):
        fields = dict(page=i + 1, pages=pages, size=len(data), checksum=zlib.adler32(data.encode()),
                      data=data[i * page_size:(i + 1) * page_size])
        part = packet(**fields)
        if i + 1 < pages:
            check(part.get("ack") == i + 1, "missing acknowledgement")
            if not i:
                check(packet(**fields) == part, "repeated page changed its acknowledgement")
    if op == "prepare":
        check(pages > 1, "fixture must exercise upload paging")
        check(packet(**fields) == part, "duplicate final page changed the snapshot")
    check(part["page"] == 1, "bad first response page")
    if op == "hello":
        page_size = part["page_size"]
        check(0 < page_size <= PAGE, "invalid page size")
    check(part["pages"] == (part["size"] + page_size - 1) // page_size, "unexpected reply pages")
    encoded = part["data"]
    for i in range(2, part["pages"] + 1):
        reply = packet(pull=i)
        check(reply["page"] == i and reply["checksum"] == part["checksum"], "bad pull")
        encoded += reply["data"]
    check(len(encoded) == part["size"] and zlib.adler32(encoded.encode()) == part["checksum"], "bad checksum")
    result = json.loads(zlib.decompress(base64.b64decode(encoded, validate=True)))
    if op == "hello" and result.get("ok"):
        check(result["page_size"] == page_size, "handshake and session page sizes differ")
    return result


def exercise(server, build):
    check(server.build == build, "wrong executable")
    for invalid in ("0", "65536"):
        wrong = subprocess.run([server.app, "--quiet", "--udp", invalid], env=server.env, capture_output=True, timeout=3)
        check(wrong.returncode != 0, "out-of-range port accepted")
    port = str(free_port(socket.SOCK_DGRAM))
    collision = subprocess.run([server.app, "--udp", port, "--launch", "unused-test-path", "--enable-lua-udp", port],
                               env=server.env, capture_output=True, timeout=3)
    check(collision.returncode != 0 and b"UDP" in collision.stderr and port.encode() in collision.stderr
          and not collision.stdout, "conflicting UDP ports were not diagnosed before startup")
    duplicate = subprocess.run(server.cmd, env=server.env, capture_output=True, timeout=3)
    check(duplicate.returncode != 0 and server.version["FactoryCC"].encode() in duplicate.stderr, "occupied UDP port misidentified")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.settimeout(3)
        peer.connect((HOST, server.udp))
        for i, locale in enumerate(("en", "zh", "en")):
            rid = f"missing-{i}"
            peer.send(json.dumps(dict(v=1, player=1, session="missing", request=rid, locale=locale, pull=1)).encode())
            reply = json.loads(peer.recv(4096))
            check(reply["request"] == rid and reply["kind"] == "protocol" and
                  reply["error"].startswith("Transfer not found") == (locale == "en"), "wrong UDP locale")
        for i, (fields, kind) in enumerate([({}, 'api'), (dict(api=server.api+1), 'api'),
                                           (dict(api=server.api, requires=['history']), 'capability')]):
            refused = request(peer, "", f"bad-api-{i}", "hello", mod_version=build, **fields)
            check(refused.get("kind") == kind and not refused.get("session"), "invalid handshake accepted")
        # Pre-API clients sent a descriptive build number and no API field.
        # Their actionable upgrade error must not be masked by an ID check.
        legacy = request(peer, "", "pre-api", "hello", mod_version="0.2.8-0-g835a722")
        check(legacy.get('kind') == 'api' and not legacy.get('session') and
              legacy.get('diagnostic', {}).get('code') == 'API_MISMATCH' and
              legacy.get('api') == server.api, 'Old Mod did not receive an API upgrade diagnostic')
        invalid = request(peer, "", "display-id", "hello", mod_version="0.2.9-123456", api=server.api)
        check(invalid.get('kind') == 'identity' and not invalid.get('session'),
              'API declaration allowed a short display label to replace the build ID')
        # Different release + full build ID, same interface. Exercise the whole
        # prepare/compile/delivery exchange on the resulting UDP session.
        partner = dict(mod_version="0.1.0-0123456789abcdef", api=server.api,
                       requires=['prepare', 'compile', 'status', 'verify', 'blueprint', 'disconnect'])
        hello = request(peer, "", "hello", "hello", **partner)
        check(hello["ok"] and hello["game_port"] == peer.getsockname()[1], "game handshake")
        check(0 < hello["page_size"] <= PAGE and hello["build"] == build, "wrong build or page size")
        send = partial(request, peer, page_size=hello["page_size"])
        print("UDP payload per page", hello["page_size"])
        sid = hello["session"]
        example = json.loads((ROOT / "web/example.json").read_bytes())
        plan = send(sid, "import", "prepare", snapshot=example)
        check(plan["ok"], plan.get("error"))
        settings = plan["settings"]
        settings["fixed_machines"] = True
        settings["optimization"] = dict(mode="manual", workers=1, islands=1, rounds=0,
                                        passes=32, samples=2, seed=1)
        payload = dict(snapshot_id=plan["snapshot_id"], settings=settings, accept="static")
        job = send(sid, "run", "compile", **payload)
        check(job["ok"] and send(sid, "run", "compile", **payload) == job, "duplicate job")
        other = send("", "second", "hello", mod_version=build, api=server.api)["session"]
        check(send(other, "close", "disconnect")["ok"], "disconnect unrelated client")
        for n in range(100):
            result = send(sid, f"status-{n}", "status", job_id=job["job_id"])
            if result.get("state") != "running":
                break
            time.sleep(.01)
        check(result.get("state") == "done", result.get("error", "unfinished"))
        bp = send(sid, "read", "blueprint", result_id=result["result_id"])
        check(bp["ok"] and bp["code"].startswith("0"), "blueprint delivery")
        check(not send(sid, "library", "history")["ok"], "game session could browse local history")
        server.connect()
        saved = server.call("history_view", id=result["history_id"])
        check(saved["record"]["source"] == "game" and saved["code"] == bp["code"],
              "game result differs from local web preview")
        updated = send(sid, "sync", "prepare", snapshot=example)
        check(updated["ok"] and updated["snapshot_id"] != plan["snapshot_id"], "session did not replace its plan")
        check(not send(sid, "old-output", "blueprint", result_id=result["result_id"])["ok"], "stale blueprint")
        check(not send(sid, "old-input", "compile", **payload)["ok"], "stale snapshot")
        payload["snapshot_id"] = updated["snapshot_id"]
        check(send(sid, "run2", "compile", **payload)["ok"], "second job")
        check(send(sid, "close", "disconnect")["ok"], "disconnect owner")
        old = send(sid, "stale", "status", job_id=job["job_id"])
        check(not old["ok"] and old["kind"] == "session", "disconnected session reused")
        fresh = send("", "reconnect", "hello", mod_version=build, api=server.api)["session"]
        check(fresh != sid, "session reused")
        for n in range(100):
            health = send(fresh, f"check-{n}", "health")
            if not health["busy"]:
                break
            time.sleep(.01)
        check(health["attached"] and not health["busy"], "worker retained after disconnect")


if __name__ == "__main__":
    with backend(sys.argv[1]) as client:
        exercise(client, json.loads(Path(sys.argv[2]).read_bytes())["build"])
