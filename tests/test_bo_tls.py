#!/usr/bin/env python3
"""
End-to-end tests of the security of bo: TLS (STARTTLS, certificate fingerprint pinning)
and the authentication token, for any client/server implementation (BO_TEST_CLIENT /
BO_TEST_SERVER).

Every case starts its own server (with its BO_AUTH_TOKEN / BO_REQUIRE_TLS) and runs
the client with its settings in config.yml:
  - the server offers TLS: the client switches to it (automatically, or with the pinned
    fingerprint), sync and remote commands work inside TLS
  - a wrong fingerprint: the client refuses the server, nothing is synced
  - tls 'off': the client stays on the plain connection
  - a token on the server: the client must send it; a missing or wrong token is rejected
  - BO_REQUIRE_TLS: plain connections (and AUTH without TLS) are rejected
  - mutual authentication by public keys: the server has authorized_keys (the public keys
    of the clients, like in ssh), the client has known_hosts (the public keys of servers)

Run:
    python3 test_bo_tls.py
"""

import functools
import hashlib
import os
import re
import shutil
import ssl
import subprocess
import sys

from bo_test_utils import (SERVER_CMD, SERVER_PORT, bo_server, check, finish, prepare_tmp_dir,
                           read_bytes)
from test_bo_sync import BO_CMD, list_files, write_file, write_test_config

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
TMP_TEST = os.path.join(SCRIPT_DIR, "tmp_test_bo_tls")

MARKER = "the server certificate sha256 "  # printed by a client after STARTTLS
TOKEN = "s3cret-token"


def server_fingerprint(bo_home):
    """ the sha-256 fingerprint of the server certificate (BO_HOME/id.crt), '' without TLS """
    cert = os.path.join(bo_home, "id.crt")
    if not os.path.isfile(cert):
        return ""
    with open(cert, encoding="utf-8") as cert_file:
        der = ssl.PEM_cert_to_DER_cert(cert_file.read())
    return hashlib.sha256(der).hexdigest()


def run_bo(args, workdir, env):
    """ run the client, return (exit code, output) """
    proc = subprocess.run(BO_CMD + args, cwd=workdir, env=env, check=False,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    return proc.returncode, proc.stdout.decode("utf-8", errors="replace")


def expect_synced(workdir, target_dir, env, tls):
    """ the sync works (inside TLS or not) and the remote command too """
    code, out = run_bo(["sync"], workdir, env)
    check(code == 0 and list_files(workdir) == list_files(target_dir), f"sync works (exit {code})")
    check((MARKER in out) == tls, "TLS was used" if tls else "TLS was not used")
    code, out = run_bo(["remote", "run", "echo", "via", "tls"], workdir, env)
    check(code == 0 and "via tls\n" in out, f"remote command works (exit {code})")
    # a line longer than one TLS record (16 KB) must arrive complete
    code, out = run_bo(["remote", "run", "head -c 20000 /dev/zero | tr '\\0' a"], workdir, env)
    check(code == 0 and "a" * 20000 in out, f"a long output line is not truncated (exit {code})")


def expect_refused(workdir, target_dir, env, expected_code, text):
    """ the client refuses the server: nothing is synced """
    code, out = run_bo(["sync"], workdir, env)
    check(code == expected_code and text in out, f"the client refused the server (exit {code})")
    check(not list_files(target_dir), "nothing was synced")


def run_case(name, checks, token="", require_tls=False, settings=None):
    """ start a server with the security environment, prepare the client config
        (tls_fingerprint 'pin' is replaced by the real fingerprint) and run the checks """
    bo_home, workdir, target_dir, server_cwd = prepare_tmp_dir(
        TMP_TEST, "bo_home", "work", "target", "server_cwd")
    write_file(os.path.join(workdir, "hello.txt"), "hello\n")
    env = os.environ.copy()
    env["BO_HOME"] = bo_home
    if token:
        env["BO_AUTH_TOKEN"] = token
    if require_tls:
        env["BO_REQUIRE_TLS"] = "1"
    print(f"--- {name} ---")
    with bo_server(server_cwd, env):
        settings = dict(settings or {})
        if settings.get("tls_fingerprint") == "pin":
            settings["tls_fingerprint"] = server_fingerprint(bo_home)
        write_test_config(workdir, target_dir, bo_home, port=SERVER_PORT, **settings)
        checks(workdir, target_dir, env)


def public_key(bo_home, cwd):
    """ 'bo config pubkey' for BO_HOME: creates the identity of this machine.
        Return (the public key as PEM, its sha-256 as hex) """
    env = os.environ.copy()
    env["BO_HOME"] = bo_home
    code, out = run_bo(["config", "pubkey"], cwd, env)
    check(code == 0 and "-----BEGIN PUBLIC KEY-----" in out,
          f"config pubkey prints the public key (exit {code})")
    pem = re.search(r"-----BEGIN PUBLIC KEY-----.*?-----END PUBLIC KEY-----", out, re.S).group(0)
    key_hash = re.search(r"Public key sha256: ([0-9a-f]{64})", out).group(1)
    return pem, key_hash


def check_identities(cli_home, srv_home, other_home, cli_pub, cli_hash):
    """ the files of the identities, the mode of the private key, the hash of the public key """
    for home in (cli_home, srv_home, other_home):
        identity = sorted(f for f in os.listdir(home) if f.startswith("id."))
        check(identity == ["id.crt", "id.key", "id.pub"],
              f"the identity of {os.path.basename(home)} is id.key, id.crt and id.pub")
    key_mode = os.stat(os.path.join(cli_home, "id.key")).st_mode & 0o777
    check(key_mode == 0o600, f"the private key is readable by the owner only (mode {key_mode:o})")
    openssl = shutil.which("openssl")
    if not openssl:
        return
    command = [openssl, "pkey", "-pubin", "-outform", "DER"]
    proc = subprocess.run(command, input=cli_pub.encode(),
                          check=True, stdout=subprocess.PIPE, timeout=30)
    reference = hashlib.sha256(proc.stdout).hexdigest()
    check(reference == cli_hash,
          "the hash of the public key is sha256 of its DER form (as openssl computes it)")


def prepare_mtls():
    """ three "machines" with their own BO_HOME (the client, the server, another one) with
        their identities, the config of the client and the server environment, as a dict """
    cli_home, srv_home, other_home, workdir, target_dir, server_cwd = prepare_tmp_dir(
        TMP_TEST, "cli_home", "srv_home", "other_home", "work", "target", "server_cwd")
    write_file(os.path.join(workdir, "hello.txt"), "hello\n")
    print("--- the identities of the machines ---")
    cli_pub, cli_hash = public_key(cli_home, server_cwd)
    srv_pub, _ = public_key(srv_home, server_cwd)
    other_pub, _ = public_key(other_home, server_cwd)
    check_identities(cli_home, srv_home, other_home, cli_pub, cli_hash)
    write_test_config(workdir, target_dir, cli_home, port=SERVER_PORT)
    client_env = os.environ.copy()
    client_env["BO_HOME"] = cli_home
    server_env = os.environ.copy()
    server_env["BO_HOME"] = srv_home
    return {
        "workdir": workdir, "target_dir": target_dir, "server_cwd": server_cwd,
        "client_env": client_env, "server_env": server_env,
        "cli_pub": cli_pub, "srv_pub": srv_pub, "other_pub": other_pub,
        "cli_cert": read_bytes(os.path.join(cli_home, "id.crt")).decode("utf-8"),
        "srv_cert": read_bytes(os.path.join(srv_home, "id.crt")).decode("utf-8"),
        "known_hosts": os.path.join(cli_home, "known_hosts"),
        "authorized_keys": os.path.join(srv_home, "authorized_keys"),
    }


def mtls_client(m, args):
    """ run the client of the mTLS cases """
    return run_bo(args, m["workdir"], m["client_env"])


def mtls_sync_works(m, name):
    """ the sync works and the server key is pinned by known_hosts """
    code, out = mtls_client(m, ["sync"])
    synced = code == 0 and list_files(m["workdir"]) == list_files(m["target_dir"])
    check(synced, f"{name}: sync works (exit {code})")
    pinned = "the server public key sha256" in out and "(known_hosts)" in out
    check(pinned, f"{name}: the server key is pinned by known_hosts")
    return out


def mtls_refused(m, name, text):
    """ the client is refused with the reason in the output """
    code, out = mtls_client(m, ["sync"])
    check(code != 0 and text in out, f"{name}: the client is refused (exit {code})")


def mtls_cases_authorized_keys(m):
    """ what the server accepts: authorized_keys """
    print("--- authorized_keys = the key of the client, known_hosts = the key of the server")
    write_file(m["authorized_keys"], m["cli_pub"])
    write_file(m["known_hosts"], m["srv_pub"])
    out = mtls_sync_works(m, "mTLS")
    check("MTLS" in out, "the server announces MTLS in the welcome")
    code, out = mtls_client(m, ["remote", "run", "echo", "via", "mtls"])
    ran = code == 0 and "via mtls\n" in out and "(known_hosts)" in out
    check(ran, f"a remote command works over mTLS (exit {code})")
    print("--- authorized_keys = the key of another machine ---")
    write_file(m["authorized_keys"], m["other_pub"])
    mtls_refused(m, "a client with another key", "authorized_keys")
    print("--- authorized_keys = comments, the certificate of the client, a second key ---")
    write_file(m["authorized_keys"],
               "# the client of Alice\n\n" + m["cli_cert"] + "\n# a second key:\n" + m["other_pub"])
    mtls_sync_works(m, "a certificate instead of the public key")
    print("--- an empty authorized_keys: nobody is authorized ---")
    write_file(m["authorized_keys"], "")
    mtls_refused(m, "an empty authorized_keys", "authorized_keys")
    print("--- no authorized_keys: any client, without a client certificate ---")
    os.remove(m["authorized_keys"])
    code, out = mtls_client(m, ["sync"])
    accepted = code == 0 and "MTLS" not in out
    check(accepted, f"without authorized_keys any client is accepted (exit {code})")
    print("--- authorized_keys appears while the server is running ---")
    write_file(m["authorized_keys"], m["other_pub"])
    mtls_refused(m, "a file added at run time", "authorized_keys")
    os.remove(m["authorized_keys"])


def mtls_cases_known_hosts(m):
    """ what the client trusts: known_hosts """
    write_file(m["authorized_keys"], m["cli_pub"])
    print("--- known_hosts = the key of another machine ---")
    write_file(m["known_hosts"], m["other_pub"])
    mtls_refused(m, "a server with another key", "known_hosts")
    write_file(m["known_hosts"], m["srv_cert"])
    mtls_sync_works(m, "the certificate of the server instead of its public key")
    print("--- known_hosts is removed: the server is not pinned ---")
    os.remove(m["known_hosts"])
    code, out = mtls_client(m, ["sync"])
    check(code == 0 and "not pinned" in out,
          "without known_hosts the client connects and reports the server key")
    write_file(m["known_hosts"], m["srv_pub"])


def mtls_cases():
    """ the server accepts only the clients of its authorized_keys, the client trusts only
        the servers of its known_hosts """
    m = prepare_mtls()
    with bo_server(m["server_cwd"], m["server_env"]):
        mtls_cases_authorized_keys(m)
        mtls_cases_known_hosts(m)


def main():
    """ run all cases, exit code 0 if all passed """
    print("=== bo security (TLS, auth token) end-to-end test ===")
    if not (os.path.isfile(BO_CMD[-1]) and os.path.isfile(SERVER_CMD[-1])):
        print("ERROR: application not found:", BO_CMD[-1], "/", SERVER_CMD[-1])
        sys.exit(1)

    synced_tls = functools.partial(expect_synced, tls=True)
    synced_plain = functools.partial(expect_synced, tls=False)

    run_case("TLS offered, client without settings", synced_tls)
    run_case("TLS offered, client with the pinned fingerprint", synced_tls,
             settings={"tls_fingerprint": "pin"})
    run_case("TLS offered, tls 'off' in the config", synced_plain, settings={"tls": "off"})
    run_case("wrong fingerprint in the config",
             lambda w, t, e: expect_refused(w, t, e, 12, "does not match"),
             settings={"tls_fingerprint": "00" * 32})
    run_case("token on the server, right token in the config", synced_tls, token=TOKEN,
             settings={"auth_token": TOKEN, "tls_fingerprint": "pin"})
    run_case("token on the server, no token in the config",
             lambda w, t, e: expect_refused(w, t, e, 13, "requires authentication"), token=TOKEN)
    run_case("token on the server, wrong token in the config",
             lambda w, t, e: expect_refused(w, t, e, 13, "Authentication failed"),
             token=TOKEN, settings={"auth_token": "wrong"})
    refused_plain = functools.partial(expect_refused, expected_code=45, text="FAILED")
    run_case("BO_REQUIRE_TLS, the client stays plain", refused_plain,
             require_tls=True, settings={"tls": "off"})
    run_case("BO_REQUIRE_TLS with a token: AUTH without TLS is rejected",
             lambda w, t, e: expect_refused(w, t, e, 13, "Authentication failed"),
             token=TOKEN, require_tls=True, settings={"tls": "off", "auth_token": TOKEN})

    mtls_cases()

    sys.exit(finish(TMP_TEST))


if __name__ == "__main__":
    main()
