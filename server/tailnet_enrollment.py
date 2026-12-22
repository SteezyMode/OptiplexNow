#!/usr/bin/env python3
"""Opt-in Tailscale-only STAGING for restricted owner credentials.

By default it STAGES public keys only. The separately enabled pairing
endpoint authenticates the owner's Tailscale source and Wolf PIN. Remote
approval can use a live Wolf UI or a short-lived, unique post-pair client
witness tied to the same Tailscale node and staged public key. Both require
explicit owner confirmation. No installation by a client .deb.
"""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
import pwd
import subprocess
import sys

from tailnet_owner_identity import (own_tailnet_ipv4, pinned_owner_id,
                                    pinned_approver_node_id, verify_owner_peer)
from owner_enrollment import (_read_private_config, stage_request,
                              pending_requests, approve_request, REQUEST_ID)
from owner_qr_approval import PAGE_PREFIX, parse_page_request, render_page
from owner_access import PolicyError
from tailnet_wolf_review import single_active_wolf_ui, approve_reviewed_owner_request
from wolf_docker_adapter import WolfDockerAPI
from tailnet_wolf_pair import (pending_owner_wolf, pair_owner_wolf,
                              host_wolf_pair_api)
from tailnet_pair_witness import PairingWitness
from tailnet_wolf_fresh import FreshPairWindow, PersonalWorkspace
from owner_access import paired_client_ids
from owner_certificate_attestation import record_proof, witnessed_candidate

PORT = 18793
ROUTE = "/v1/owner/enrollment/request"
REVIEW_ROUTE = "/v1/owner/enrollment/wolf-candidate"
APPROVE_ROUTE = "/v1/owner/enrollment/approve"
PAIRED_CANDIDATE_ROUTE = "/v1/owner/enrollment/paired-candidate"
PAIR_PENDING_ROUTE = "/v1/owner/wolf-pair/pending"
PAIR_APPROVE_ROUTE = "/v1/owner/wolf-pair/approve"
PAIR_PREPARE_ROUTE = "/v1/owner/wolf-pair/prepare"
PROOF_ROUTE = "/v1/owner/enrollment/certificate-proof"
WORKSPACE_ROUTE = "/v1/owner/wolf-workspace"
MUSIC_ROUTE = "/v1/owner/music/access"
CONNECTION_ROUTE = "/v1/owner/connection"
MEDIA_ROUTE = "/v1/owner/media"
DOWNLOADS_ROUTE = "/v1/owner/downloads"
HOST_CONTROL_ROUTE = "/v1/owner/host-control"
MAX_DOWNLOAD_REPLY = 262144
MAX_BODY = 1024
MAX_PROOF_BODY = 11000
MAX_RESPONSE = 512


def make_handler(owner_user_id, state_dir, *, verify=verify_owner_peer,
                 stage=stage_request, wolf_factory=WolfDockerAPI,
                 approve=approve_reviewed_owner_request,
                 remote_approve_enabled=False, owner_pair_enabled=False,
                 pair_api=host_wolf_pair_api, commit=approve_request,
                 witness=None, require_fresh_pairing=False, fresh_window=None,
                 pending=pending_requests, wolf_config=None,
                 approver_node_id=None, owner_music_enabled=False,
                 music_issue=None, personal_workspace_folder=None):
    workspace = (PersonalWorkspace(personal_workspace_folder, wolf_config)
                 if personal_workspace_folder else None)
    witness = witness if witness is not None else PairingWitness()
    fresh_window = fresh_window if fresh_window is not None else FreshPairWindow()

    class Handler(BaseHTTPRequestHandler):
        server_version = "NOW-Enrollment-Staging"
        sys_version = ""
        protocol_version = "HTTP/1.0"

        def setup(self):
            super().setup()
            self.connection.settimeout(3)

        def _send(self, status, data):
            body = json.dumps(data, separators=(",", ":")).encode("ascii")
            limit = (MAX_DOWNLOAD_REPLY if self.path == DOWNLOADS_ROUTE else
                     32768 if self.path == HOST_CONTROL_ROUTE else
                     8192 if self.path == MUSIC_ROUTE else MAX_RESPONSE)
            if len(body) > limit:
                body = b'{"success":false,"status":"unavailable"}'
                status = 500
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            self.wfile.write(body)

        def _send_html(self, status, markup, nonce):
            payload = markup.encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("X-Frame-Options", "DENY")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy",
                "default-src 'none'; script-src 'nonce-" + nonce +
                "'; style-src 'nonce-" + nonce +
                "'; connect-src 'self'; form-action 'none'; "
                "frame-ancestors 'none'; base-uri 'none'")
            self.end_headers()
            self.wfile.write(payload)

        def _verified_owner(self):
            if (len(self.headers.get_all("Host") or []) != 1
                    or self.headers["Host"] !=
                       f"{self.server.server_address[0]}:{self.server.server_address[1]}"
                    or self.headers.get("Transfer-Encoding") is not None):
                return False
            # Only the browser page's approval POST may carry an Origin;
            # it must match the exact local Tailnet host. Other routes keep
            # rejecting Origin, and all routes verify the real Tailscale peer.
            origin = self.headers.get("Origin")
            expected = ("http://" + self.server.server_address[0] + ":" +
                        str(self.server.server_address[1]))
            if (origin is not None and not (
                    self.path == APPROVE_ROUTE and origin == expected)):
                return False
            if self.headers.get("Sec-Fetch-Site") == "cross-site":
                return False
            return verify(self.client_address[0], owner_user_id)

        def _read_json(self, max_body):
            if self.headers.get("Content-Type") != "application/json":
                raise ValueError("Invalid type")
            size = self.headers.get("Content-Length", "")
            if not size.isascii() or not size.isdecimal():
                raise ValueError("Invalid length")
            length = int(size)
            if length < 2 or length > max_body:
                raise ValueError("Invalid request size")
            return json.loads(self.rfile.read(length))

        def _downloads(self, obj):
            # _verified_owner has authenticated THIS connection through the
            # local Tailscale daemon. Downloads are independent of Wolf.
            if os.geteuid() == 0 or os.getuid() != os.geteuid():
                raise PolicyError("Owner service account required")
            config = _read_private_config()
            if config["enabled"] is not True or config["legacy_links_reviewed"] is not True:
                raise PolicyError("Host owner services not enabled")
            from owner_games_request import _validated_request, handle_download_request
            action = _validated_request(obj)
            if not action.startswith("downloads_"):
                raise PolicyError("Not a Downloads action")
            if obj.get("stream") is not True:
                self._send(200, handle_download_request(action, obj))
                return
            self.send_response(200)
            self.send_header("Content-Type", "application/x-ndjson")
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            count = 0
            def emit(snapshot):
                nonlocal count
                count += 1
                line = json.dumps(snapshot, ensure_ascii=True,
                                  separators=(",", ":")).encode("ascii") + b"\n"
                if len(line) > MAX_DOWNLOAD_REPLY or count > 128:
                    raise PolicyError("Downloads stream exceeded bounds")
                self.wfile.write(line)
                self.wfile.flush()
            try:
                result = handle_download_request(action, obj, search_emitter=emit)
                if result is not None:
                    emit(result)
            except (OSError, PolicyError, ValueError, TypeError, RuntimeError):
                # The response has started: never send a second HTTP status.
                # A broken stream is a failure, not permission for SSH retry.
                try:
                    emit({"success": False, "status": "unavailable"})
                except (OSError, PolicyError):
                    pass

        def do_POST(self):
            if self.path not in (ROUTE, APPROVE_ROUTE, PAIR_APPROVE_ROUTE,
                                  PAIR_PREPARE_ROUTE, PAIRED_CANDIDATE_ROUTE,
                                  PROOF_ROUTE, MUSIC_ROUTE, DOWNLOADS_ROUTE, HOST_CONTROL_ROUTE,
                                  WORKSPACE_ROUTE):
                self._send(404, {"success": False, "status": "not_found"})
                return
            identity = self._verified_owner()
            if not identity or (self.path == APPROVE_ROUTE
                                and (approver_node_id is None
                                     or identity[1] != approver_node_id)
                                and wolf_config is not None) or (
                                self.path == APPROVE_ROUTE
                                and approver_node_id is not None
                                and identity[1] != approver_node_id):
                self._send(403, {"success": False, "status": "forbidden"})
                return
            if ((self.path in (APPROVE_ROUTE, PAIRED_CANDIDATE_ROUTE)
                 and not remote_approve_enabled)
                    or (self.path in (PAIR_APPROVE_ROUTE, PAIR_PREPARE_ROUTE)
                        and not owner_pair_enabled)
                    or (self.path == PAIR_PREPARE_ROUTE and not require_fresh_pairing)
                    or (self.path == PAIRED_CANDIDATE_ROUTE and not owner_pair_enabled)):
                self._send(403, {"success": False, "status": "disabled"})
                return
            if self.path == MUSIC_ROUTE and (not owner_music_enabled or identity[0]!=owner_user_id):
                self._send(403, {"success": False, "status": "disabled"})
                return
            try:
                obj = self._read_json(
                    MAX_PROOF_BODY if self.path in (PROOF_ROUTE, WORKSPACE_ROUTE) else
                    2048 if self.path == DOWNLOADS_ROUTE else MAX_BODY)
                if self.path == WORKSPACE_ROUTE:
                    if workspace is None or not owner_pair_enabled or not require_fresh_pairing:
                        raise PolicyError("Personal workspace is not enabled")
                    self._send(200, workspace.handle(identity, self.client_address[0], obj, wolf_factory()))
                    return
                if self.path == HOST_CONTROL_ROUTE:
                    if os.geteuid() == 0 or os.getuid() != os.geteuid():
                        raise PolicyError("Owner service account required")
                    config = _read_private_config()
                    if config["enabled"] is not True or config["legacy_links_reviewed"] is not True:
                        raise PolicyError("Host owner services not enabled")
                    from personal_host_controls import execute
                    self._send(200, execute(obj))
                    return
                if self.path == DOWNLOADS_ROUTE:
                    self._downloads(obj)
                    return
                if self.path == MUSIC_ROUTE:
                    from music_household import issue
                    from music_device_provision import ProvisionError
                    try:
                        result = (music_issue or issue)(state_dir, identity, obj)
                    except ProvisionError:
                        raise PolicyError("Music provider unavailable") from None
                    self._send(200, result)
                    return
                if self.path == PROOF_ROUTE:
                    if not remote_approve_enabled or wolf_config is None:
                        raise PolicyError("Certificate binding is not enabled")
                    if (not isinstance(obj, dict) or set(obj) != {
                            "request_id", "certificate_pem", "signature_b64"}
                            or not all(isinstance(value, str)
                                       for value in obj.values())):
                        raise ValueError("Invalid Moonlight proof payload")
                    client_id = record_proof(
                        state_dir, obj["request_id"],
                        observed_source=self.client_address[0],
                        certificate_pem=obj["certificate_pem"],
                        signature_b64=obj["signature_b64"],
                        wolf_config=wolf_config, wolf_api=wolf_factory())
                    # A successfully staged key is still NOT approved.
                    self._send(200, {"success": True, "status": "proof_recorded"})
                    return
                if self.path == PAIR_PREPARE_ROUTE:
                    if obj != {}:
                        raise ValueError("Pair preparation accepts only empty payload")
                    result = fresh_window.prepare(
                        identity, self.client_address[0], call_api=pair_api)
                    self._send(200, result)
                    return
                if self.path == PAIR_APPROVE_ROUTE:
                    if remote_approve_enabled:
                        # Source-bound review opt-in captures the baseline.
                        before = paired_client_ids(wolf_factory()(
                            "GET", "/api/v1/clients"))
                    if require_fresh_pairing:
                        result = fresh_window.pair(
                            identity, self.client_address[0],
                            obj, call_api=pair_api)
                    else:
                        result = pair_owner_wolf(self.client_address[0], obj,
                                                 call_api=pair_api)
                    if remote_approve_enabled:
                        # Only a successful host-side PIN approval creates
                        # a candidate. Plain Wolf pairing is unchanged.
                        witness.paired(identity, self.client_address[0], before)
                    self._send(200, result)
                    return
                if self.path == ROUTE:
                    if (not isinstance(obj, dict)
                            or set(obj) != {"version", "public_key"}
                            or type(obj["version"]) is not int
                            or obj["version"] != 1):
                        raise ValueError("Invalid public-key request")
                    result = stage(state_dir, obj["public_key"],
                                   source_ip=self.client_address[0])
                    if remote_approve_enabled and owner_pair_enabled:
                        witness.staged(identity, self.client_address[0],
                                       result["request_id"])
                    # Don't advertise QR when only the older source-based
                    # review was enabled. The actual client requires a
                    # configured certificate verifier AND a pinned phone.
                    result = dict(result, phone_approval_available=(
                        remote_approve_enabled and wolf_config is not None
                        and approver_node_id is not None))
                    self._send(202, result)
                    return
                if self.path == PAIRED_CANDIDATE_ROUTE:
                    if (not isinstance(obj, dict)
                            or set(obj) != {"request_id"}
                            or not isinstance(obj["request_id"], str)):
                        raise ValueError("Invalid pending owner request")
                    try:
                        client_id = witness.candidate(
                            identity, self.client_address[0],
                            obj["request_id"], wolf_factory())
                    except PolicyError:
                        self._send(409, {"success": False,
                                         "status": "no_fresh_pair"})
                        return
                    self._send(200, {"success": True, "wolf_client_id": client_id})
                    return
                # A separately authenticated owner must deliberately choose
                # and confirm the Wolf ID observed in the current stream.
                # The host independently re-reads paired/active Wolf state.
                if (not isinstance(obj, dict)
                        or set(obj) not in (
                            {"request_id", "code", "wolf_client_id", "confirmed"},
                            {"request_id", "code", "wolf_client_id",
                             "confirmed", "source"})
                        or obj.get("confirmed") is not True
                        or any(not isinstance(obj[key], str)
                               for key in ("request_id", "code", "wolf_client_id"))):
                    raise ValueError("Explicit reviewed approval required")
                if "source" in obj and obj["source"] != "recent_pair":
                    raise PolicyError("Unsupported enrollment review source")
                if wolf_config is not None and "source" in obj:
                    raise PolicyError("Legacy pairing witness cannot bypass certificate proof")
                if "source" in obj:
                    if not owner_pair_enabled:
                        raise PolicyError("Pairing witness feature disabled")
                    observed = witness.candidate(
                        identity, self.client_address[0],
                        obj["request_id"], wolf_factory())
                    if obj["wolf_client_id"] != observed:
                        raise PolicyError("Wolf device differs from trusted pairing witness")
                    # No lobby or session shutdown: still explicitly
                    # confirmed by the owner, and bound to a fresh
                    # server-observed client plus staged key on this node.
                    result = commit(state_dir, obj["request_id"], obj["code"],
                                    observed, confirmed=True,
                                    wolf_api=wolf_factory())
                else:
                    approval_kwargs = (
                        {"wolf_config": wolf_config}
                        if wolf_config is not None else {})
                    result = approve(
                        state_dir, obj["request_id"], obj["code"],
                        obj["wolf_client_id"], wolf_api=wolf_factory(),
                        approval=True, **approval_kwargs)
                if (not isinstance(result, dict)
                        or result.get("success") is not True
                        or result.get("status") != "approved"):
                    raise PolicyError("Host approval was not committed")
                if "source" in obj:
                    witness.consumed(identity, self.client_address[0],
                                     obj["request_id"])
                # Avoid returning Wolf secrets or the host file paths.
                self._send(200, {"success": True, "status": "approved"})
            except (OSError, PolicyError, ValueError, TypeError, UnicodeError,
                    KeyError, RuntimeError, subprocess.TimeoutExpired):
                self._send(400, {"success": False, "status": "denied"})

        def do_GET(self):
            if self.path == MEDIA_ROUTE:
                if not self._verified_owner():
                    self._send(403, {"success": False, "status": "forbidden"})
                    return
                try:
                    config = _read_private_config()
                    if config["enabled"] is not True or config["legacy_links_reviewed"] is not True:
                        raise PolicyError("Host owner services not enabled")
                    from media_endpoint import inspect_local_jellyfin
                    media = inspect_local_jellyfin()
                    # Public instance ID and same-host route only; no tokens.
                    media.pop("name", None)
                    self._send(200, {"success": True, **media})
                except (OSError, PolicyError, ValueError, TypeError, KeyError):
                    self._send(409, {"success": False, "status": "unavailable"})
                return
            if self.path == CONNECTION_ROUTE:
                if not self._verified_owner():
                    self._send(403, {"success": False, "status": "forbidden"})
                    return
                # Discover the actual service account, never client input.
                if os.geteuid() == 0:
                    self._send(409, {"success": False, "status": "unavailable"})
                    return
                self._send(200, {"success": True, "version": 1,
                                 "user": pwd.getpwuid(os.geteuid()).pw_name})
                return
            if self.path.startswith(PAGE_PREFIX):
                page_peer = self._verified_owner()
                if (not remote_approve_enabled or not page_peer or
                        (wolf_config is not None and approver_node_id is None)
                        or (approver_node_id is not None and
                            page_peer[1] != approver_node_id)):
                    self._send(403, {"success": False, "status": "forbidden"})
                    return
                try:
                    request_id = parse_page_request(self.path)
                    request = next(
                        (entry for entry in pending(state_dir)
                         if entry["request_id"] == request_id), None)
                    if request is None:
                        raise ValueError("Unknown or expired enrollment request")
                    markup, nonce = render_page(
                        request_id, request["fingerprint"],
                        request["seconds_remaining"])
                except (OSError, PolicyError, ValueError, TypeError,
                        KeyError, RuntimeError):
                    self._send(404, {"success": False, "status": "not_found"})
                    return
                self._send_html(200, markup, nonce)
                return
            review_request_id = None
            if self.path.startswith(REVIEW_ROUTE + "/"):
                review_request_id = self.path[len(REVIEW_ROUTE) + 1:]
                if not REQUEST_ID.fullmatch(review_request_id):
                    self._send(404, {"success": False, "status": "not_found"})
                    return
            if review_request_id is None and self.path != PAIR_PENDING_ROUTE:
                self._send(404, {"success": False, "status": "not_found"})
                return
            owner = self._verified_owner()
            if not owner or (
                    review_request_id is not None and not remote_approve_enabled) or (
                    review_request_id is not None and wolf_config is not None
                    and (approver_node_id is None or
                         owner[1] != approver_node_id)) or (
                    self.path == PAIR_PENDING_ROUTE and not owner_pair_enabled):
                self._send(403, {"success": False, "status": "forbidden"})
                return
            if self.path == PAIR_PENDING_ROUTE:
                try:
                    if require_fresh_pairing:
                        result = fresh_window.pending(
                            owner, self.client_address[0],
                            call_api=pair_api)
                    else:
                        result = pending_owner_wolf(self.client_address[0],
                                                    call_api=pair_api)
                    self._send(200, result)
                except (OSError, PolicyError, ValueError, TypeError, RuntimeError):
                    self._send(409, {"success": False, "status": "unavailable"})
                return
            try:
                request = next(
                    (item for item in pending(state_dir)
                     if item["request_id"] == review_request_id), None)
                if not request or not request.get("source_ip"):
                    raise PolicyError("No source-bound pending request")
                if wolf_config is not None:
                    candidate = witnessed_candidate(
                        state_dir, review_request_id,
                        wolf_config=wolf_config, wolf_api=wolf_factory())
                else:
                    candidate = single_active_wolf_ui(
                        wolf_factory(), expected_source=request["source_ip"])
            except (OSError, PolicyError, ValueError, TypeError,
                    KeyError, RuntimeError):
                self._send(409, {"success": False, "status": "no_unique_wolf_ui"})
                return
            self._send(200, {"success": True, "wolf_client_id": candidate})

        def log_message(self, fmt, *args):
            # Never log enrollment codes, remote identities or raw key data.
            pass

    return Handler


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serve", action="store_true")
    parser.add_argument("--approver-node-id-file", help=(
        "Required host-local private Tailscale StableID of the trusted "
        "owner phone; same-account clients may request but not self-approve."))
    parser.add_argument("--wolf-config", help=(
        "Opt-in trusted local host Wolf TOML path for certificate-based QR "
        "proof; e.g. /etc/wolf/cfg/config.toml. Never a client-supplied path."))
    parser.add_argument("--owner-id-file", required=True,
                        help="Existing installer-pinned private numeric owner ID file")
    parser.add_argument("--enable-remote-approval", action="store_true",
                        help="EXPERIMENTAL: allow pinned owner to confirm one active Wolf UI device remotely")
    parser.add_argument("--enable-owner-wolf-pairing", action="store_true",
                        help="EXPERIMENTAL: allow only pinned owner to pair own Tailscale node to Wolf")
    parser.add_argument("--require-fresh-wolf-pairing", action="store_true",
                        help="EXPERIMENTAL: only approve new pairing requests after owner-prepared baseline")
    parser.add_argument("--enable-owner-music", action="store_true",
                        help="Allow only the pinned owner account to provision and renew Music on its nodes")
    parser.add_argument("--personal-workspace-folder", help="Existing host-pinned shared Steam folder ID")
    args = parser.parse_args(argv)
    try:
        if args.personal_workspace_folder and (not args.wolf_config or not args.require_fresh_wolf_pairing):
            raise PolicyError("Personal workspace needs trusted Wolf config and silent pairing")
        if args.personal_workspace_folder:
            PersonalWorkspace(args.personal_workspace_folder, args.wolf_config)
        if args.require_fresh_wolf_pairing and not args.enable_owner_wolf_pairing:
            raise ValueError("Fresh request proof requires owner pairing endpoint")
        if args.enable_remote_approval and not args.approver_node_id_file:
            raise PolicyError("Remote approval requires a pre-pinned owner phone")
        approver_node = (pinned_approver_node_id(args.approver_node_id_file)
                         if args.approver_node_id_file else None)
        owner_id = pinned_owner_id(args.owner_id_file)
        host_ip = own_tailnet_ipv4()
        config = _read_private_config()
        if args.enable_owner_music and (config["enabled"] is not True or config["legacy_links_reviewed"] is not True):
            raise PolicyError("Music requires a reviewed owner host")
        if args.wolf_config:
            if not args.enable_remote_approval and not args.personal_workspace_folder:
                raise PolicyError("Certificate proof needs an enabled owner feature")
            from moonlight_cert_identity import _paired_host_certs
            _paired_host_certs(args.wolf_config)
        if not args.serve:
            print("Tailnet owner enrollment staging preflight passed; nothing started.")
            return 0
        # Never bind 0.0.0.0, localhost relay, or a public listening address.
        with HTTPServer((host_ip, PORT), make_handler(
                owner_id, config["state_dir"],
                remote_approve_enabled=args.enable_remote_approval,
                owner_pair_enabled=args.enable_owner_wolf_pairing,
                require_fresh_pairing=args.require_fresh_wolf_pairing,
                wolf_config=args.wolf_config,
                approver_node_id=approver_node,
                owner_music_enabled=args.enable_owner_music,
                personal_workspace_folder=args.personal_workspace_folder)) as server:
            server.timeout = 3
            print("Owner staging enabled on the host's Tailscale address only.")
            server.serve_forever(poll_interval=0.2)
        return 0
    except (OSError, ValueError, PermissionError, PolicyError):
        print("Owner staging unavailable; no credentials were granted.",
              file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
