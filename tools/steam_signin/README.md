# Optional Steam sign-in

The standalone tool verifies a Steam account through the system browser. The Steam authorization page opens directly by default. Its completion page shows the verified SteamID64 and available Steam nickname and avatar. You can save the profile for display in the game. The tool runs independently of the game, CEF, and Steamworks. Game-server authentication, ownership, presence, and Workshop subscriptions require their own authorized Steam interfaces. [Valve authentication documentation](https://partner.steamgames.com/doc/features/auth#openid)

## Use the sign-in tool

Use Python 3.9 or later. On Windows, the game installation has this layout after deploying the client files.

```text
GarrysMod/
    Steam Login.cmd
    garrysmod/gameinfo.txt
    tools/steam_signin/steam_signin.py
    steam-signin.json                     optional broker configuration
```

Double-click `Steam Login.cmd` to open the Steam authorization page. Enter Steam credentials only on `steamcommunity.com`. With no game-root broker configuration, the tool opens a temporary callback on an available `127.0.0.1` port on the same device. Steam redirects the browser there, and the tool verifies the signed response with Steam over HTTPS. The callback expires within five minutes. The console stays open to show the outcome.

From the OpenGMoS console, run `loginsteam` to open Steam in the system browser. This uses the same-device callback, even if a standalone broker is configured. On Windows, once the tool saves the verified profile, the browser offers **Return to OpenGMoS** for one minute. If Windows keeps the browser in the foreground, select the OpenGMoS window from the taskbar. If Steam verification fails, the result identifies the stage or HTTP status without printing any login fields. The standalone tool can use your configured HTTPS broker instead.

To use the client from a terminal, run the following from the repository root. Supply the actual game directory containing `gameinfo.txt` when saving a profile for the game. The same option works on Linux, macOS, and Android with Termux when Python can write to that directory.

```text
python tools/steam_signin/steam_signin.py
python tools/steam_signin/steam_signin.py --game-dir /path/to/GarrysMod/garrysmod
python tools/steam_signin/steam_signin.py --local --no-browser
python tools/steam_signin/steam_signin.py --broker https://your-actual-broker.example --json
```

Set the optional UTF-8 configuration file to a trusted HTTPS broker origin if you need hosted sign-in. Use `--local` to choose the direct flow even when that file exists. Use the hosted option if network or browser configuration prevents the callback to `127.0.0.1`.

```json
{"broker": "https://auth.example.org"}
```

On Windows, macOS and Linux the tool opens the default browser. On Android with Termux it uses `termux-open-url` when available. With `--no-browser` or when browser handoff is unavailable, open the printed URL yourself. The default local flow requires the tool and the browser to be on the same device. Native mobile wrappers can use the HTTPS broker interface and hand the validated browser URL to the system browser.

The hosted flow asks for the tool's eight-character code at the configured broker site before continuing to `steamcommunity.com`. After either flow verifies the identity, the browser displays the account details. The tool prints the SteamID64 to standard output and any available nickname and avatar URL to standard error. With `--json`, standard output includes `steamid64` and, when available, `personaname` and `avatar_url`.

Local sign-in looks up the public profile for the verified account without a Web API key. If Steam's legacy public XML feed is unavailable or omits profile fields, the identity can still be verified and the missing fields are left out. The hosted broker can use the Web API for profile lookup. [Steam Community data](https://partner.steamgames.com/documentation/community_data)

With `Steam Login.cmd` or `--game-dir`, the client saves `cfg/hl2sb_steam_profile.vdf` and, when available, `cfg/hl2sb_steam_avatar_<SteamID64>.jpg` under the selected game directory. These files contain display data for the local game. Steam credentials and polling tokens are never saved. Without a game directory the client only displays the result. Steamworks takes priority when it supplies native account information.

## Host the broker

Deploy `broker.py` and `steam_signin.py` together. Use one WSGI process with multiple threads behind a trusted HTTPS reverse proxy. The example uses [Waitress](https://docs.pylonsproject.org/projects/waitress/en/latest/runner.html) and a loopback connection to the reverse proxy. Replace `auth.example.org` with your HTTPS hostname. Use a certificate trusted by the users' Python and browsers. Configure a lowercase origin with no path, trailing slash, credentials, or explicit default port. Permit outbound TLS to `steamcommunity.com` and keep the host clock synchronized.

```sh
cd tools/steam_signin
python -m pip install waitress
export STEAM_SIGNIN_ORIGIN=https://auth.example.org
waitress-serve --listen=127.0.0.1:8765 --url-scheme=https --max-request-body-size=4096 --call broker:create_app
```

In PowerShell, set the variable with `$env:STEAM_SIGNIN_ORIGIN = 'https://auth.example.org'`. Bind Waitress to loopback as shown and expose only the HTTPS reverse proxy. The proxy must preserve the public `Host` header, apply request limits, and avoid logging request paths, query strings, cookies or bodies for the sign-in routes. Those routes contain short-lived session material. Session state exists only in memory. A process restart invalidates unfinished sign-ins. Multiple independent WSGI processes with round-robin routing cannot share those sessions.

To show nicknames and avatars, obtain a Steam Web API user key for the broker domain and set `STEAM_SIGNIN_WEB_API_KEY` using the broker's server-side secret configuration. Leave this key out of client configuration and source control. Permit outbound TLS to `api.steampowered.com`. The broker sends the key in the request header and uses only the profile whose SteamID matches the verified login. A missing key, API failure, or unavailable profile fields still allows SteamID verification. [Request a Steam Web API user key](https://steamcommunity.com/dev/apikey) · [Valve profile API](https://partner.steamgames.com/doc/webapi/ISteamUser#GetPlayerSummaries)

For a publicly reachable broker, apply a per-source rate limit to the start endpoint, and a higher shared limit to poll and browser routes. The following Nginx example uses a 10/minute start limit with a burst of five and allows steady three-second polling. Install a valid certificate for the actual hostname. When Nginx is behind a CDN, use the CDN rate limits or configure the real peer address using only trusted proxy ranges.

```nginx
# In the http block
limit_req_zone $binary_remote_addr zone=steam_start:10m rate=10r/m;
limit_req_zone $binary_remote_addr zone=steam_flow:10m rate=2r/s;

server {
    listen 443 ssl;
    server_name auth.example.org;
    ssl_certificate /path/to/fullchain.pem;
    ssl_certificate_key /path/to/private-key.pem;

    access_log off;
    error_log /dev/null;
    client_max_body_size 4k;
    limit_req_status 429;

    location = /v1/steam/start {
        limit_req zone=steam_start burst=5 nodelay;
        proxy_set_header Host $http_host;
        proxy_pass http://127.0.0.1:8765;
    }
    location /v1/steam/ {
        limit_req zone=steam_flow burst=20 nodelay;
        proxy_set_header Host $http_host;
        proxy_pass http://127.0.0.1:8765;
    }
    location / { return 404; }
}
```

## API for mobile wrappers

- `POST /v1/steam/start` with JSON `{}` returns `login_url`, `user_code`, `poll_token`, `expires_in` and `interval`. Open only URLs on the configured HTTPS origin that match `/v1/steam/browser/` followed by a 43-character base64url identifier. Display the user code in the wrapper and open the system browser on request. The user enters the code on the broker before proceeding to Steam.
- `POST /v1/steam/poll` with JSON `{"poll_token":"…"}` returns `pending`, `denied`, `expired` or `authorized` in `status`. The authorized response includes `steamid64`, with optional `personaname` and `avatar_url`, and is delivered at most once. Treat the name as plain text. Use the indicated poll interval and deadline. Never put the poll token in a URL or persist it. Validate HTTPS certificates and reject redirects on the API calls.
- On the broker, sign-in binds the Steam callback to the original browser and session. The broker checks session expiry, signed callback fields, and one-time response nonces, and verifies the assertion over TLS with the fixed Steam provider. [OpenID 2.0 assertion verification](https://openid.net/specs/openid-authentication-2_0.html#verify_assertions)
