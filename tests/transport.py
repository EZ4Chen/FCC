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

from backend import HOST, ROOT, backend, check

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
    wrong = subprocess.run([server.app, "--quiet", "--udp", "18434"], env=server.env, capture_output=True, timeout=3)
    check(wrong.returncode != 0 and b"18433" in wrong.stderr, "ambiguous game port accepted")
    duplicate = subprocess.run(server.cmd, env=server.env, capture_output=True, timeout=3)
    check(duplicate.returncode != 0 and build.encode() in duplicate.stderr, "occupied UDP port misidentified")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.settimeout(3)
        peer.connect((HOST, server.udp))
        for i, locale in enumerate(("en", "zh", "en")):
            rid = f"missing-{i}"
            peer.send(json.dumps(dict(v=1, player=1, session="missing", request=rid, locale=locale, pull=1)).encode())
            reply = json.loads(peer.recv(4096))
            check(reply["request"] == rid and reply["kind"] == "protocol" and
                  reply["error"].startswith("Transfer not found") == (locale == "en"), "wrong UDP locale")
        hello = request(peer, "", "hello", "hello", mod_version=build)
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
        other = send("", "second", "hello", mod_version=build)["session"]
        check(send(other, "close", "disconnect")["ok"], "disconnect unrelated client")
        for n in range(100):
            result = send(sid, f"status-{n}", "status", job_id=job["job_id"])
            if result.get("state") != "running":
                break
            time.sleep(.01)
        check(result.get("state") == "done", result.get("error", "unfinished"))
        bp = send(sid, "read", "blueprint", result_id=result["result_id"])
        check(bp["ok"] and bp["code"].startswith("0"), "blueprint delivery")
        check(send(sid, "run2", "compile", **payload)["ok"], "second job")
        check(send(sid, "close", "disconnect")["ok"], "disconnect owner")
        old = send(sid, "stale", "status", job_id=job["job_id"])
        check(not old["ok"] and old["kind"] == "session", "disconnected session reused")
        fresh = send("", "reconnect", "hello", mod_version=build)["session"]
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
