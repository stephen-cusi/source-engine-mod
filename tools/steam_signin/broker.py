"""A WSGI relying party for the Steam sign-in tool."""

from dataclasses import dataclass, field
import hashlib
from http import HTTPStatus
from http.client import HTTPException
from http.cookies import CookieError, SimpleCookie
import json
import os
import re
import secrets
from threading import Lock
from time import monotonic
from urllib.error import URLError
from urllib.parse import urlencode, urlsplit
from urllib.request import ProxyHandler, Request, build_opener

from steam_signin import (
    NoRedirect,
    OPENID_TTL,
    STEAM_AVATAR_ORIGINS,
    form_fields,
    profile_body,
    steam_avatar_url,
    steam_display_fields,
    steam_openid_url,
    unique_fields,
    validated_claim,
    verify_with_steam,
)


STEAM_SUMMARIES_ENDPOINT = "https://api.steampowered.com/ISteamUser/GetPlayerSummaries/v2/"
TOKEN = re.compile(r"[A-Za-z0-9_-]{43}")
CODE = re.compile(r"[A-Z2-9]{8}")
CODE_ALPHABET = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
TTL = OPENID_TTL
POLL_INTERVAL = 3
MAX_SESSIONS = 1024
MAX_NONCES = 4096
PREFIX = "/v1/steam/"
COOKIE_NAME = "__Secure-steam_signin"
PROFILE_TIMEOUT = 4
MAX_PROFILE_RESPONSE = 16_384


def digest(value):
    return hashlib.sha256(value.encode("ascii")).digest()


def response(start_response, status, body, content_type, headers=(), allow_form=False, allow_avatar=False):
    status = HTTPStatus(status)
    csp = "default-src 'none'; frame-ancestors 'none'; base-uri 'none'; "
    csp += "form-action 'self' https://steamcommunity.com" if allow_form else "form-action 'none'"
    if allow_avatar:
        csp += "; img-src " + " ".join(STEAM_AVATAR_ORIGINS)
    start_response(
        f"{status.value} {status.phrase}",
        [
            ("Content-Type", content_type),
            ("Content-Length", str(len(body))),
            ("Cache-Control", "no-store"),
            # A same-origin browser POST needs its Origin header to remain intact.
            ("Referrer-Policy", "same-origin" if allow_form else "no-referrer"),
            ("X-Content-Type-Options", "nosniff"),
            ("Strict-Transport-Security", "max-age=31536000"),
            ("Content-Security-Policy", csp),
            *headers,
        ],
    )
    return [body]


def json_response(start_response, status, **values):
    return response(start_response, status, json.dumps(values).encode("ascii"), "application/json")


def page(start_response, status, title, body, allow_form=False, allow_avatar=False):
    html = f'<!doctype html><html lang="en"><meta charset="utf-8"><title>{title}</title><h1>{title}</h1>{body}</html>'
    return response(start_response, status, html.encode("utf-8"), "text/html; charset=utf-8",
                    allow_form=allow_form, allow_avatar=allow_avatar)


def request_body(environ, content_type):
    if environ.get("CONTENT_TYPE", "").split(";", 1)[0].strip().lower() != content_type:
        raise ValueError("Unexpected content type")
    size = environ.get("CONTENT_LENGTH", "")
    if not re.fullmatch(r"[0-9]{1,3}", size) or not 0 < int(size) <= 512:
        raise ValueError("Invalid body length")
    body = environ["wsgi.input"].read(int(size))
    if len(body) != int(size):
        raise ValueError("Incomplete body")
    return body.decode("utf-8")


def get_steam_profile(steamid, api_key):
    url = STEAM_SUMMARIES_ENDPOINT + "?" + urlencode({"steamids": steamid})
    request = Request(url, headers={"Accept": "application/json", "X-WebAPI-Key": api_key})
    try:
        opener = build_opener(ProxyHandler({}), NoRedirect())
        with opener.open(request, timeout=PROFILE_TIMEOUT) as reply:
            data = reply.read(MAX_PROFILE_RESPONSE + 1)
        if len(data) > MAX_PROFILE_RESPONSE:
            return {}
        players = json.loads(data, object_pairs_hook=unique_fields)["response"]["players"]
        if not isinstance(players, list) or len(players) != 1 or not isinstance(players[0], dict):
            return {}
        player = players[0]
        if player.get("steamid") != steamid:
            return {}
    except (URLError, OSError, HTTPException, ValueError, TypeError, KeyError, RecursionError):
        # Profile lookup is optional. Never expose the key, network errors, or Steam's response.
        return {}

    for field in ("avatarfull", "avatarmedium", "avatar"):
        avatar = steam_avatar_url(player.get(field))
        if avatar:
            break
    return steam_display_fields(player.get("personaname"), avatar)


def profile_page(start_response, steamid, profile):
    return page(start_response, 200, "Steam sign-in verified", profile_body(steamid, profile),
                allow_avatar="avatar_url" in profile)


@dataclass
class Session:
    browser_key: bytes
    poll_key: bytes
    code_hash: bytes
    expires: float
    attempts: int = 0
    status: str = "pending"
    state: str = ""
    cookie_hash: bytes = b""
    steamid: str = ""
    profile: dict = field(default_factory=dict)


class Broker:
    def __init__(self, origin, api_key=""):
        parts = urlsplit(origin)
        if (parts.scheme != "https" or not parts.hostname or parts.username is not None or
                parts.path or parts.query or parts.fragment or origin != "https://" + parts.netloc or
                not re.fullmatch(r"[a-z0-9][a-z0-9.-]*(?::[1-9][0-9]{0,4})?", parts.netloc) or
                parts.port in (0, 443)):
            raise ValueError("STEAM_SIGNIN_ORIGIN must be a canonical HTTPS origin without a path or credentials")
        self.origin = origin
        self.host = parts.netloc
        self.api_key = api_key if re.fullmatch(r"[0-9a-fA-F]{32}", api_key) else ""
        self.lock = Lock()
        self.by_browser = {}
        self.by_poll = {}
        self.used_nonces = {}

    def remove(self, session):
        del self.by_browser[session.browser_key]
        del self.by_poll[session.poll_key]

    def prune(self):
        now = monotonic()
        for session in list(self.by_poll.values()):
            if session.expires <= now:
                self.remove(session)
        for nonce, expiry in list(self.used_nonces.items()):
            if expiry <= now:
                del self.used_nonces[nonce]

    def start(self, start_response):
        browser_id = secrets.token_urlsafe(32)
        poll_token = secrets.token_urlsafe(32)
        code = "".join(secrets.choice(CODE_ALPHABET) for _ in range(8))
        session = Session(digest(browser_id), digest(poll_token), digest(code), monotonic() + TTL)
        with self.lock:
            self.prune()
            if len(self.by_poll) >= MAX_SESSIONS:
                return json_response(start_response, 429, error="Sign-in is busy")
            self.by_browser[session.browser_key] = session
            self.by_poll[session.poll_key] = session
        return json_response(start_response, 200, login_url=self.origin + PREFIX + "browser/" + browser_id,
                             poll_token=poll_token, user_code=code, expires_in=TTL, interval=POLL_INTERVAL)

    def poll(self, start_response, token):
        with self.lock:
            self.prune()
            session = self.by_poll.get(digest(token))
            if session is None:
                return json_response(start_response, 200, status="expired")
            if session.status in ("authorized", "denied"):
                self.remove(session)
                if session.status == "authorized":
                    return json_response(start_response, 200, status="authorized", steamid64=session.steamid,
                                         **session.profile)
                return json_response(start_response, 200, status="denied")
        return json_response(start_response, 200, status="pending")

    def browser(self, environ, start_response, method, browser_id):
        if method == "POST":
            if environ.get("HTTP_ORIGIN") != self.origin:
                return page(start_response, 403, "Invalid sign-in request", "<p>Start again from the sign-in tool.</p>")
            fields = form_fields(request_body(environ, "application/x-www-form-urlencoded"))
            code = fields.get("code", "").strip().upper()
            if fields.keys() != {"code"} or not CODE.fullmatch(code):
                return page(start_response, 400, "Invalid code", "<p>Enter the eight characters shown by your sign-in tool.</p>")
        with self.lock:
            self.prune()
            session = self.by_browser.get(digest(browser_id))
            if session is None or session.state or session.status != "pending":
                return page(start_response, 410, "Sign-in unavailable", "<p>Start a new sign-in from the tool.</p>")
            if method == "GET":
                return self.code_page(start_response, browser_id)
            if not secrets.compare_digest(session.code_hash, digest(code)):
                session.attempts += 1
                if session.attempts >= 5:
                    session.status = "denied"
                    return page(start_response, 403, "Too many attempts", "<p>Start a new sign-in from the tool.</p>")
                return self.code_page(start_response, browser_id, bad_code=True)
            session.state = secrets.token_urlsafe(32)
            cookie = secrets.token_urlsafe(32)
            session.cookie_hash = digest(cookie)
            callback_path = PREFIX + "callback/" + browser_id
            return_to = self.return_to(browser_id, session)
        target = steam_openid_url(self.origin + "/", return_to)
        cookie_header = f"{COOKIE_NAME}={cookie}; Max-Age={TTL}; Path={callback_path}; Secure; HttpOnly; SameSite=Lax"
        return response(start_response, 303, b"", "text/plain", [("Location", target), ("Set-Cookie", cookie_header)])

    @staticmethod
    def code_page(start_response, browser_id, bad_code=False):
        error = "<p>The code did not match.</p>" if bad_code else ""
        return page(start_response, 400 if bad_code else 200, "Sign in with Steam",
                    f"{error}<p>Use only the code shown by the sign-in tool you opened yourself.</p>"
                    f'<form method="post" action="{PREFIX}browser/{browser_id}">'
                    '<label>Sign-in code <input name="code" minlength="8" maxlength="8" '
                    'autocomplete="off" required></label> <button>Continue to Steam</button></form>'
                    "<p>Enter your Steam credentials only on steamcommunity.com.</p>", allow_form=True)

    def return_to(self, browser_id, session):
        return self.origin + PREFIX + "callback/" + browser_id + "?state=" + session.state

    def callback(self, environ, start_response, browser_id):
        query = environ.get("QUERY_STRING", "")
        if len(query) > 4096:
            raise ValueError("Oversized assertion")
        fields = form_fields(query)
        state = fields.get("state", "")
        cookies = SimpleCookie()
        try:
            cookies.load(environ.get("HTTP_COOKIE", ""))
        except CookieError as exc:
            raise ValueError("Malformed callback cookie") from exc
        cookie = cookies[COOKIE_NAME].value if COOKIE_NAME in cookies else ""
        with self.lock:
            self.prune()
            session = self.by_browser.get(digest(browser_id))
            if (session is None or session.status != "pending" or not session.state or
                    not TOKEN.fullmatch(state) or not TOKEN.fullmatch(cookie) or
                    not secrets.compare_digest(session.state, state) or
                    not secrets.compare_digest(session.cookie_hash, digest(cookie))):
                return page(start_response, 403, "Invalid or expired sign-in", "<p>Start again from the sign-in tool.</p>")
            if fields.get("openid.mode") == "cancel":
                session.status = "denied"
                return page(start_response, 200, "Sign-in cancelled", "<p>You can close this tab.</p>")
            steamid, nonce = validated_claim(fields, self.return_to(browser_id, session))
            if nonce in self.used_nonces or len(self.used_nonces) >= MAX_NONCES:
                return page(start_response, 403, "Steam response unavailable", "<p>Start again from the sign-in tool.</p>")
            session.status = "verifying"
        failure = verify_with_steam(fields)
        with self.lock:
            self.prune()
            if self.by_browser.get(session.browser_key) is not session:
                return page(start_response, 410, "Sign-in expired", "<p>Start again from the sign-in tool.</p>")
            if failure is not None or nonce in self.used_nonces or len(self.used_nonces) >= MAX_NONCES:
                session.status = "denied"
                message = failure if failure is not None else "This login response cannot be used."
                return page(start_response, 403, "Steam sign-in could not be verified", f"<p>{escape(message)}</p>")
            # An assertion may arrive up to TTL seconds before its timestamp.
            self.used_nonces[nonce] = monotonic() + 2 * TTL
        profile = {}
        if self.api_key and session.expires - monotonic() > PROFILE_TIMEOUT + POLL_INTERVAL:
            profile = get_steam_profile(steamid, self.api_key)
        with self.lock:
            self.prune()
            if self.by_browser.get(session.browser_key) is not session:
                return page(start_response, 410, "Sign-in expired", "<p>Start again from the sign-in tool.</p>")
            session.steamid = steamid
            session.profile = profile
            session.status = "authorized"
        return profile_page(start_response, steamid, profile)

    def __call__(self, environ, start_response):
        method = environ.get("REQUEST_METHOD")
        path = environ.get("PATH_INFO", "")
        if environ.get("wsgi.url_scheme") != "https" or environ.get("HTTP_HOST", "").lower() != self.host:
            return json_response(start_response, 400, error="HTTPS origin required")
        try:
            if method == "POST" and path == PREFIX + "start":
                data = json.loads(request_body(environ, "application/json"), object_pairs_hook=unique_fields)
                if data == {}:
                    return self.start(start_response)
                raise ValueError("Invalid start request")
            if method == "POST" and path == PREFIX + "poll":
                data = json.loads(request_body(environ, "application/json"), object_pairs_hook=unique_fields)
                if isinstance(data, dict) and data.keys() == {"poll_token"}:
                    token = data["poll_token"]
                    if isinstance(token, str) and TOKEN.fullmatch(token):
                        return self.poll(start_response, token)
                raise ValueError("Invalid poll request")
            prefix, _, browser_id = path.rpartition("/")
            if TOKEN.fullmatch(browser_id):
                if prefix == PREFIX + "browser" and method in ("GET", "POST"):
                    return self.browser(environ, start_response, method, browser_id)
                if prefix == PREFIX + "callback" and method == "GET":
                    return self.callback(environ, start_response, browser_id)
        except ValueError:
            if path.startswith((PREFIX + "browser/", PREFIX + "callback/")):
                return page(start_response, 400, "Invalid sign-in request", "<p>Start again from the sign-in tool.</p>")
            return json_response(start_response, 400, error="Invalid request")
        return json_response(start_response, 404, error="Not found")


def create_app():
    return Broker(os.environ["STEAM_SIGNIN_ORIGIN"], os.environ.get("STEAM_SIGNIN_WEB_API_KEY", ""))
