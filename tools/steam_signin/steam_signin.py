#!/usr/bin/env python3
"""Verify a Steam account in your browser and display its profile."""

import argparse
from datetime import datetime, timezone
from html import escape
import json
import os
import re
import secrets
import shutil
import ssl
import subprocess
import sys
import tempfile
import time
import webbrowser
from http.client import HTTPException
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import BoundedSemaphore, Event, Lock
from urllib.error import HTTPError, URLError
from urllib.parse import parse_qsl, urlencode, urlsplit
from urllib.request import HTTPSHandler, HTTPRedirectHandler, Request, build_opener
from xml.etree import ElementTree


TOKEN = re.compile(r"[A-Za-z0-9_-]{43}")
USER_CODE = re.compile(r"[A-Z2-9]{8}")
DNS_NAME = re.compile(r"(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)*"
                      r"[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?")
PUBLIC_INDIVIDUAL_STEAMID64 = 76561197960265728
STEAM_ENDPOINT = "https://steamcommunity.com/openid/login"
OPENID_NAMESPACE = "http://specs.openid.net/auth/2.0"
SELECT_ID = OPENID_NAMESPACE + "/identifier_select"
STEAM_ID = re.compile(r"https?://steamcommunity\.com/openid/id/([0-9]{17})")
NONCE_TIME = re.compile(r"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z")
OPENID_TTL = 300
MAX_RESPONSE = 4096
MAX_AVATAR = 128 * 1024
STEAM_AVATAR_ORIGINS = (
    "https://avatars.steamstatic.com",
    "https://avatars.akamai.steamstatic.com",
    "https://avatars.cloudflare.steamstatic.com",
    "https://avatars.fastly.steamstatic.com",
    "https://steamcdn-a.akamaihd.net",
)
STEAM_AVATAR_PATH = re.compile(
    r"/(?:steamcommunity/public/images/avatars/[0-9a-f]{2}/)?[0-9a-f]{40}(?:_medium|_full)?\.jpg"
)


class SignInError(Exception):
    """An error safe to display without leaking Steam sign-in data."""


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, request, response, code, message, headers, new_url):
        # Poll requests carry a secret. Never forward them to a redirect target.
        return None


def https_origin(value):
    if not isinstance(value, str) or not re.fullmatch(r"https://[A-Za-z0-9.:-]+/?", value):
        raise SignInError("The broker must be an HTTPS origin such as https://auth.example.org.")
    try:
        parsed = urlsplit(value)
        port = parsed.port
    except ValueError:
        raise SignInError("The broker port is invalid.") from None
    if not parsed.hostname or len(parsed.hostname) > 253 or not DNS_NAME.fullmatch(parsed.hostname):
        raise SignInError("The broker hostname is invalid.")
    if port == 0 or parsed.netloc.endswith(":") or parsed.netloc.count(":") > 1:
        raise SignInError("The broker port is invalid.")
    return f"https://{parsed.hostname}" + (f":{port}" if port not in (None, 443) else "")


def read_broker_origin(args):
    if args.broker is not None:
        return https_origin(args.broker)
    config_path = args.config
    if config_path is None and args.game_dir is not None:
        candidate = args.game_dir.parent / "steam-signin.json"
        if candidate.exists():
            config_path = candidate
    if config_path is None:
        if not args.prompt:
            return None
        try:
            return https_origin(input("Trusted Steam sign-in broker (HTTPS URL): ").strip())
        except EOFError:
            raise SignInError("No broker origin was provided.") from None
    try:
        with config_path.open("rb") as config_file:
            raw = config_file.read(MAX_RESPONSE + 1)
        if len(raw) > MAX_RESPONSE:
            raise SignInError("The broker configuration is too large.")
        config = json.loads(raw.decode("utf-8"))
    except (OSError, UnicodeError, ValueError, RecursionError):
        raise SignInError("Could not read the broker configuration as UTF-8 JSON.") from None
    if not isinstance(config, dict) or set(config) != {"broker"}:
        raise SignInError('The configuration must contain only a "broker" HTTPS origin.')
    return https_origin(config["broker"])


def unique_fields(pairs):
    fields = {}
    for key, value in pairs:
        if key in fields:
            raise ValueError("Duplicate field")
        fields[key] = value
    return fields


def form_fields(body):
    return unique_fields(parse_qsl(body, keep_blank_values=True, strict_parsing=True,
                                   errors="strict", max_num_fields=24))


def steam_openid_url(realm, return_to):
    return STEAM_ENDPOINT + "?" + urlencode({
        "openid.ns": OPENID_NAMESPACE,
        "openid.mode": "checkid_setup",
        "openid.return_to": return_to,
        "openid.realm": realm,
        "openid.identity": SELECT_ID,
        "openid.claimed_id": SELECT_ID,
    })


def validated_claim(fields, return_to):
    if (fields.get("openid.ns") != OPENID_NAMESPACE or
            fields.get("openid.mode") != "id_res" or
            fields.get("openid.op_endpoint") != STEAM_ENDPOINT or
            fields.get("openid.return_to") != return_to or
            not fields.get("openid.sig") or not fields.get("openid.assoc_handle")):
        raise ValueError("Unexpected Steam response")
    required = {"op_endpoint", "return_to", "response_nonce", "assoc_handle", "claimed_id", "identity"}
    signed = fields.get("openid.signed", "").split(",")
    if not required.issubset(signed) or len(signed) != len(set(signed)):
        raise ValueError("Unsigned assertion field")
    identity = fields.get("openid.claimed_id", "")
    match = STEAM_ID.fullmatch(identity)
    if not match or fields.get("openid.identity") != identity:
        raise ValueError("Invalid Steam identity")
    steamid = match[1]
    if not 0 < int(steamid) - PUBLIC_INDIVIDUAL_STEAMID64 <= 0xFFFFFFFF:
        raise ValueError("Invalid Steam account number")
    nonce = fields.get("openid.response_nonce", "")
    if not 20 <= len(nonce) <= 255 or not NONCE_TIME.fullmatch(nonce[:20]):
        raise ValueError("Malformed nonce")
    stamp = datetime.fromisoformat(nonce[:19]).replace(tzinfo=timezone.utc).timestamp()
    if abs(time.time() - stamp) >= OPENID_TTL:
        raise ValueError("Stale nonce")
    return steamid, nonce


def verify_with_steam(fields):
    verification_fields = {key: value for key, value in fields.items() if key.startswith("openid.")}
    verification_fields["openid.mode"] = "check_authentication"
    request = Request(STEAM_ENDPOINT, data=urlencode(verification_fields).encode("ascii"),
                      headers={"Content-Type": "application/x-www-form-urlencoded", "Accept": "text/plain",
                               "User-Agent": "OpenGMoS Steam Sign-in"}, method="POST")
    try:
        # Steam may be reachable through the configured HTTPS proxy used by this device.
        opener = build_opener(NoRedirect())
        with opener.open(request, timeout=8) as reply:
            data = reply.read(MAX_RESPONSE + 1)
            if reply.status != 200 or len(data) > MAX_RESPONSE:
                return "Steam returned an unexpected verification response."
    except HTTPError as error:
        with error:
            return f"Steam's verification endpoint returned HTTP {error.code}."
    except URLError as error:
        if isinstance(error.reason, ssl.SSLError):
            return "The encrypted connection to Steam could not be verified."
        return "The tool could not contact Steam to verify the login."
    except (OSError, HTTPException):
        return "The connection to Steam failed during login verification."
    try:
        values = unique_fields(line.split(":", 1) for line in data.decode("utf-8-sig").rstrip("\r\n").splitlines())
    except ValueError:
        return "Steam returned a malformed verification response."
    if values.get("ns") != OPENID_NAMESPACE or values.get("is_valid") not in ("true", "false"):
        return "Steam returned an unexpected verification response."
    if values["is_valid"] == "false":
        return "Steam rejected this signed login response. Start a new sign-in."
    return None


def steam_avatar_url(value):
    if not isinstance(value, str) or len(value) > 200:
        return ""
    for origin in STEAM_AVATAR_ORIGINS:
        if value.startswith(origin) and STEAM_AVATAR_PATH.fullmatch(value[len(origin):]):
            return value
    return ""


def steam_display_fields(personaname, avatar):
    profile = {}
    if isinstance(personaname, str):
        personaname = "".join(character for character in personaname[:128] if character.isprintable()).strip()
        if personaname:
            profile["personaname"] = personaname
    avatar = steam_avatar_url(avatar)
    if avatar:
        profile["avatar_url"] = avatar
    return profile


def public_steam_profile(steamid):
    # Optional display fields come from a public Steam endpoint after identity verification.
    limit = 64 * 1024
    url = f"https://steamcommunity.com/profiles/{steamid}/?xml=1"
    request = Request(url, headers={"Accept": "text/xml, application/xml"})
    try:
        opener = build_opener(NoRedirect())
        with opener.open(request, timeout=4) as reply:
            if reply.status != 200:
                return {}
            data = reply.read(limit + 1)
        if len(data) > limit:
            return {}
        document = data.decode("utf-8-sig")
        if "<!DOCTYPE" in document or "<!ENTITY" in document:
            return {}
        profile = ElementTree.fromstring(document)
        if profile.tag == "profile" and profile.findtext("steamID64") == steamid:
            return steam_display_fields(profile.findtext("steamID"), profile.findtext("avatarFull"))
    except (URLError, OSError, HTTPException, UnicodeError, ElementTree.ParseError):
        pass
    return {}


def profile_body(steamid, profile, return_path=None):
    avatar = profile.get("avatar_url")
    personaname = profile.get("personaname")
    body = f"<p>SteamID64 <code>{steamid}</code></p>"
    if personaname:
        body += f"<p>Steam name <strong><bdi>{escape(personaname)}</bdi></strong></p>"
    if avatar:
        body += f'<p><img src="{escape(avatar)}" width="128" height="128" alt="Steam profile avatar"></p>'
    if not (avatar and personaname):
        body += "<p>Some Steam profile details are unavailable.</p>"
    if return_path is not None:
        return body + f'<form method="post" action="{escape(return_path)}"><button>Return to OpenGMoS</button></form>'
    return body + "<p>Return to the sign-in tool. You can close this tab.</p>"


def api_request(opener, origin, route, payload, timeout):
    request = Request(
        origin + route,
        data=json.dumps(payload).encode("utf-8"),
        headers={"Content-Type": "application/json", "Accept": "application/json"},
        method="POST",
    )
    try:
        with opener.open(request, timeout=timeout) as response:
            if response.status != 200 or response.headers.get_content_type() != "application/json":
                raise SignInError("The broker did not return a valid API response.")
            raw = response.read(MAX_RESPONSE + 1)
        if len(raw) > MAX_RESPONSE:
            raise SignInError("The broker response is too large.")
        result = json.loads(raw.decode("utf-8"))
    except HTTPError as error:
        with error:
            if error.code == 429:
                raise SignInError("The broker is rate-limiting requests. Wait before trying again.") from None
            raise SignInError(f"The broker returned HTTP {error.code}.") from None
    except (URLError, OSError, HTTPException):
        raise SignInError("The HTTPS broker could not be reached or its TLS certificate could not be verified.") from None
    except (UnicodeError, ValueError, RecursionError):
        raise SignInError("The broker returned invalid JSON.") from None
    if not isinstance(result, dict):
        raise SignInError("The broker response is not a JSON object.")
    return result


def open_browser(url):
    # Android applications can hand this URL to their own system-browser intent.
    # On Android with Termux the supplied entry point does that for us.
    if hasattr(sys, "getandroidapilevel") or (sys.platform.startswith("linux") and "TERMUX_VERSION" in os.environ):
        termux_browser = shutil.which("termux-open-url")
        if termux_browser is None:
            return False
        try:
            subprocess.run([termux_browser, url], check=True, timeout=5)
        except (OSError, subprocess.SubprocessError):
            return False
        return True
    try:
        return webbrowser.open(url, new=2, autoraise=True)
    except (OSError, webbrowser.Error):
        return False


def return_to_game(pid, hwnd):
    # The game passes its own native window handle, and the browser never receives it.
    import ctypes
    from ctypes import wintypes

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    for name in ("IsWindowVisible", "IsIconic", "SetForegroundWindow"):
        function = getattr(user32, name)
        function.argtypes = [wintypes.HWND]
        function.restype = wintypes.BOOL
    for name in ("ShowWindowAsync", "FlashWindow"):
        function = getattr(user32, name)
        function.argtypes = [wintypes.HWND, wintypes.INT]
        function.restype = wintypes.BOOL
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetWindowThreadProcessId.restype = wintypes.DWORD
    owner = wintypes.DWORD()
    if not (user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner)) and owner.value == pid
            and user32.IsWindowVisible(hwnd)):
        return False
    if user32.IsIconic(hwnd):
        user32.ShowWindowAsync(hwnd, 9)  # SW_RESTORE
    if user32.SetForegroundWindow(hwnd):
        return True
    user32.FlashWindow(hwnd, True)
    return False


def local_sign_in(no_browser, game_dir, opener, game_window):
    # The unguessable callback path belongs to one attempt and is covered by Steam's signed return_to.
    callback_path = "/steam/callback/" + secrets.token_urlsafe(32)
    return_path = "/steam/return/" + secrets.token_urlsafe(32) if game_window else None
    finished = Event()
    verification_lock = Lock()
    profile = None
    failure = None
    completion_deadline = None
    return_deadline = None

    class CallbackHandler(BaseHTTPRequestHandler):
        def setup(self):
            self.request.settimeout(3)
            super().setup()

        def log_message(self, *args):
            pass  # Never log the path, assertion, or browser headers.

        def reply(self, status, title, body, allow_avatar=False, allow_return=False):
            response = (f'<!doctype html><html lang="en"><meta charset="utf-8"><title>{title}</title>'
                        f'<h1>{title}</h1>{body}</html>').encode("utf-8")
            form_action = "'self'" if allow_return else "'none'"
            csp = f"default-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action {form_action}"
            if allow_avatar:
                csp += "; img-src " + " ".join(STEAM_AVATAR_ORIGINS)
            self.send_response(status)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(response)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Content-Security-Policy", csp)
            self.end_headers()
            self.wfile.write(response)

        def do_GET(self):
            path, _, query = self.path.partition("?")
            if (self.headers.get_all("Host") != [host] or len(query) > MAX_RESPONSE
                    or not secrets.compare_digest(path.encode("iso-8859-1"), callback_path.encode("ascii"))):
                return self.reply(404, "No matching sign-in", "<p>Start a new sign-in from the tool.</p>")
            with verification_lock:
                if finished.is_set() or profile is not None or time.monotonic() >= deadline:
                    return self.reply(410, "Sign-in unavailable", "<p>Start a new sign-in from the tool.</p>")
                self.verify_callback(query)

        def do_POST(self):
            origins = self.headers.get_all("Origin")
            if (self.headers.get_all("Host") != [host] or return_path is None
                    or not secrets.compare_digest(self.path.encode("iso-8859-1"), return_path.encode("ascii"))
                    or origins not in (None, [origin], ["null"])):
                return self.reply(404, "No return request", "<p>Return to OpenGMoS from the taskbar.</p>")
            with verification_lock:
                if finished.is_set() or return_deadline is None or time.monotonic() >= return_deadline:
                    return self.reply(410, "Return link expired", "<p>Return to OpenGMoS from the taskbar.</p>")
                try:
                    focused = return_to_game(*game_window)
                    message = "You can close this tab." if focused else "Select OpenGMoS on the taskbar."
                    return self.reply(200, "Steam profile saved", f"<p>{message}</p>")
                finally:
                    finished.set()

        def verify_callback(self, query):
            nonlocal profile, failure, completion_deadline, return_deadline
            try:
                fields = form_fields(query)
                if fields.get("openid.mode") == "cancel":
                    try:
                        return self.reply(200, "Sign-in cancelled", "<p>You can close this tab.</p>")
                    finally:
                        finished.set()
                steamid, _ = validated_claim(fields, return_url)
            except (ValueError, OverflowError):
                return self.reply(400, "Invalid Steam response", "<p>Start a new sign-in from the tool.</p>")
            completion_deadline = time.monotonic() + 25
            failure = verify_with_steam(fields)
            if failure is not None:
                try:
                    return self.reply(403, "Steam sign-in could not be verified", f"<p>{escape(failure)}</p>")
                finally:
                    finished.set()
            details = public_steam_profile(steamid)
            candidate = {"steamid64": steamid, **details}
            if game_dir is not None:
                try:
                    save_game_profile(game_dir, candidate, opener)
                except SignInError as error:
                    failure = str(error)
                    try:
                        return self.reply(500, "Steam profile could not be saved", f"<p>{escape(failure)}</p>")
                    finally:
                        finished.set()
            profile = candidate
            if return_path is not None:
                return_deadline = time.monotonic() + 60
            try:
                return self.reply(200, "Steam sign-in verified", profile_body(steamid, details, return_path),
                                  allow_avatar="avatar_url" in details, allow_return=return_path is not None)
            finally:
                if return_path is None:
                    finished.set()

    class LocalServer(ThreadingHTTPServer):
        allow_reuse_address = False
        workers = BoundedSemaphore(4)

        def process_request(self, request, client_address):
            if not self.workers.acquire(blocking=False):
                self.shutdown_request(request)
                return
            try:
                super().process_request(request, client_address)
            except Exception:
                self.workers.release()
                raise

        def process_request_thread(self, request, client_address):
            try:
                super().process_request_thread(request, client_address)
            finally:
                self.workers.release()

        def handle_error(self, request, client_address):
            pass  # No diagnostics containing browser data.

    try:
        server = LocalServer(("127.0.0.1", 0), CallbackHandler)
    except OSError:
        raise SignInError("Could not listen on this device for the Steam browser response.") from None
    with server:
        host = f"127.0.0.1:{server.server_port}"
        origin = f"http://{host}"
        return_url = origin + callback_path
        url = steam_openid_url(origin + "/", return_url)
        deadline = time.monotonic() + OPENID_TTL
        print("Only enter your Steam password on https://steamcommunity.com.", file=sys.stderr)
        if no_browser or not open_browser(url):
            print(f"Open this URL in the browser on this device: {url}", file=sys.stderr)
        while not finished.is_set():
            remaining = (return_deadline or completion_deadline or deadline) - time.monotonic()
            if remaining <= 0:
                if profile is not None:
                    break
                raise SignInError("Steam sign-in expired. If the Steam page rejected the local callback, use your configured HTTPS broker.")
            server.timeout = min(0.5, remaining)
            server.handle_request()
    if profile is None:
        raise SignInError(failure or "Steam sign-in was declined.")
    return profile


def display_sign_in(origin, session, no_browser):
    prefix = origin + "/v1/steam/browser/"
    url = session.get("login_url")
    user_code = session.get("user_code")
    if not isinstance(url, str) or not url.startswith(prefix) or not TOKEN.fullmatch(url[len(prefix):]):
        raise SignInError("The broker returned an invalid browser URL.")
    if not isinstance(user_code, str) or not USER_CODE.fullmatch(user_code):
        raise SignInError("The broker returned an invalid verification code.")
    print(f"On {origin}, enter this verification code: {user_code}", file=sys.stderr)
    print("Only enter your Steam password on https://steamcommunity.com.", file=sys.stderr)
    if no_browser or not open_browser(url):
        print(f"Open this URL in your browser: {url}", file=sys.stderr)


def poll_profile(opener, origin, poll_token, deadline, interval):
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= interval:
            raise SignInError("Steam sign-in expired. Start again to create a new session.")
        time.sleep(interval)
        result = api_request(opener, origin, "/v1/steam/poll", {"poll_token": poll_token},
                             min(10, max(0.1, deadline - time.monotonic())))
        if time.monotonic() > deadline:
            raise SignInError("Steam sign-in expired. Start again to create a new session.")
        status = result.get("status")
        if status == "pending":
            continue
        if status == "denied":
            raise SignInError("Steam sign-in was declined.")
        if status == "expired":
            raise SignInError("Steam sign-in expired. Start again to create a new session.")
        steamid = result.get("steamid64")
        if (status != "authorized" or not isinstance(steamid, str)
                or not re.fullmatch(r"[0-9]{17}", steamid)
                or not 0 < int(steamid) - PUBLIC_INDIVIDUAL_STEAMID64 <= 0xFFFFFFFF):
            raise SignInError("The broker returned an invalid Steam identity.")
        return {"steamid64": steamid, **steam_display_fields(result.get("personaname"), result.get("avatar_url"))}


def hosted_sign_in(opener, origin, no_browser):
    started = time.monotonic()
    session = api_request(opener, origin, "/v1/steam/start", {}, 10)
    poll_token = session.get("poll_token")
    expires = session.get("expires_in")
    interval = session.get("interval")
    if (not isinstance(poll_token, str) or not TOKEN.fullmatch(poll_token)
            or type(expires) is not int or not 1 <= expires <= 600
            or type(interval) is not int or not 1 <= interval <= 60 or interval >= expires):
        raise SignInError("The broker returned an invalid sign-in session.")
    display_sign_in(origin, session, no_browser)
    return poll_profile(opener, origin, poll_token, started + expires, interval)


def read_avatar(opener, url):
    request = Request(url, headers={"Accept": "image/jpeg"})
    try:
        with opener.open(request, timeout=10) as response:
            if response.status != 200 or response.headers.get_content_type() != "image/jpeg":
                return None
            data = response.read(MAX_AVATAR + 1)
    except (URLError, OSError, HTTPException):
        return None
    if len(data) <= MAX_AVATAR and data.startswith(b"\xff\xd8\xff") and data.endswith(b"\xff\xd9"):
        return data
    return None


def atomic_write(path, data):
    temporary_path = None
    try:
        with tempfile.NamedTemporaryFile(mode="wb", dir=path.parent, delete=False) as stream:
            temporary_path = Path(stream.name)
            stream.write(data)
        temporary_path.replace(path)
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)


def save_game_profile(game_dir, profile, opener):
    steamid = profile["steamid64"]
    values = {"steamid64": steamid}
    if "personaname" in profile:
        values["personaname"] = profile["personaname"]
    avatar = None
    if "avatar_url" in profile:
        avatar = read_avatar(opener, profile["avatar_url"])
        if avatar is None:
            print("Steam avatar could not be downloaded. Saving the Steam identity and available name.", file=sys.stderr)
    cfg_dir = game_dir / "cfg"
    try:
        cfg_dir.mkdir(exist_ok=True)
        if avatar is not None:
            avatar_name = f"hl2sb_steam_avatar_{steamid}.jpg"
            atomic_write(cfg_dir / avatar_name, avatar)
            values["avatar"] = avatar_name
        lines = ['"SteamBrowserProfile"', "{"]
        for key, value in values.items():
            escaped = value.replace("\\", "\\\\").replace('"', '\\"')
            lines.append(f'\t"{key}" "{escaped}"')
        lines.extend(("}", ""))
        atomic_write(cfg_dir / "hl2sb_steam_profile.vdf", "\n".join(lines).encode("utf-8"))
    except OSError:
        raise SignInError("Could not save the Steam profile in the selected game's cfg directory.") from None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--broker", metavar="HTTPS_ORIGIN", help="the Steam sign-in broker you trust")
    source.add_argument("--config", type=Path, metavar="FILE", help="a UTF-8 JSON file with a broker origin")
    source.add_argument("--local", action="store_true", help="open Steam directly and ignore game-root broker configuration")
    parser.add_argument("--prompt", action="store_true", help="ask for a broker origin instead of defaulting to local sign-in")
    parser.add_argument("--game-dir", type=Path, metavar="DIRECTORY", help="save the display profile to this game directory")
    parser.add_argument("--return-to-game", nargs=2, metavar=("PID", "HWND"), help=argparse.SUPPRESS)
    parser.add_argument("--no-browser", action="store_true", help="print the sign-in link without opening it")
    parser.add_argument("--json", action="store_true", help="print the verified SteamID64 and available profile details as JSON")
    args = parser.parse_args()
    try:
        game_window = None
        window_values = args.return_to_game or (
            os.environ.get("HL2SB_STEAM_GAME_PID"), os.environ.get("HL2SB_STEAM_GAME_WINDOW"))
        if any(value is not None for value in window_values):
            if (sys.platform != "win32" or args.broker or args.config or args.prompt
                    or not all(value and re.fullmatch(r"[0-9]{1,20}", value) for value in window_values)):
                raise SignInError("Invalid OpenGMoS return window.")
            pid, hwnd = map(int, window_values)
            if not (0 < pid <= 0xFFFFFFFF and 0 < hwnd <= (0xFFFFFFFF if sys.maxsize <= 0x7FFFFFFF else 0xFFFFFFFFFFFFFFFF)):
                raise SignInError("Invalid OpenGMoS return window.")
            game_window = pid, hwnd
        if len(sys.argv) == 1:
            parents = Path(__file__).resolve().parents
            if len(parents) > 2:
                installed_game = parents[2] / "garrysmod"
                if (installed_game / "gameinfo.txt").is_file():
                    args.game_dir = installed_game
        if args.game_dir is not None:
            args.game_dir = args.game_dir.resolve()
            if not (args.game_dir / "gameinfo.txt").is_file():
                raise SignInError("The selected game directory must contain gameinfo.txt.")
        if game_window is not None and args.game_dir is None:
            raise SignInError("The OpenGMoS game directory is required.")
        origin = None if args.local or game_window is not None else read_broker_origin(args)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.load_default_certs()
        opener = build_opener(HTTPSHandler(context=context), NoRedirect())
        if origin is None:
            profile = local_sign_in(args.no_browser, args.game_dir, opener, game_window)
        else:
            profile = hosted_sign_in(opener, origin, args.no_browser)
            if args.game_dir is not None:
                save_game_profile(args.game_dir, profile, opener)
        if args.game_dir is not None:
            print("Steam display profile saved for the game.", file=sys.stderr)
    except SignInError as error:
        print(error, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("\nSteam sign-in cancelled.", file=sys.stderr)
        return 130
    # These values are for display. Game servers require separate authentication.
    if args.json:
        print(json.dumps(profile))
    else:
        print(profile["steamid64"])
        if "personaname" in profile:
            print(f'Steam name: {profile["personaname"]}', file=sys.stderr)
        if "avatar_url" in profile:
            print(f'Steam avatar: {profile["avatar_url"]}', file=sys.stderr)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    finally:
        if len(sys.argv) == 1 and sys.stdin is not None and sys.stdin.isatty():
            try:
                input("Press Enter to close.")
            except (EOFError, KeyboardInterrupt):
                pass
