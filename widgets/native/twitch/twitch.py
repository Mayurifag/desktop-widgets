import asyncio
import base64
import io
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import urlsplit

import aiohttp
import keyring
from PIL import Image, ImageOps

SERVICE = "local.desktop-widgets"
SCOPE = "user:read:follows"
AUTH = "https://id.twitch.tv/oauth2/"
API = "https://api.twitch.tv/helix/"
CACHE = Path.home() / ".cache/desktop-widgets/twitch.json"


class SignInRequired(Exception):
    pass


async def post(session, endpoint, **data):
    async with session.post(
        AUTH + endpoint, data=data, allow_redirects=False
    ) as response:
        result = await response.json()
        if response.status == 400 and result.get("message") == "authorization_pending":
            return None
        if response.status in (400, 401, 403):
            raise SignInRequired
        response.raise_for_status()
        return result


def save(client_id, tokens):
    credentials = {
        "client_id": client_id,
        "access_token": tokens["access_token"],
        "refresh_token": tokens["refresh_token"],
    }
    keyring.set_password(SERVICE, "twitch", json.dumps(credentials))
    return credentials


async def connect(session, client_id):
    device = await post(session, "device", client_id=client_id, scopes=SCOPE)
    print(
        "Open https://www.twitch.tv/activate and enter", device["user_code"], flush=True
    )
    deadline = time.monotonic() + device["expires_in"]
    while time.monotonic() < deadline:
        await asyncio.sleep(device["interval"])
        tokens = await post(
            session,
            "token",
            client_id=client_id,
            device_code=device["device_code"],
            scopes=SCOPE,
            grant_type="urn:ietf:params:oauth:grant-type:device_code",
        )
        if tokens:
            save(client_id, tokens)
            print("Connected to Twitch.")
            return
    raise SignInRequired


async def get(session, url, credentials, params=None):
    headers = {
        "Authorization": "Bearer " + credentials["access_token"],
        "Client-Id": credentials["client_id"],
    }
    async with session.get(
        url, headers=headers, params=params, allow_redirects=False
    ) as response:
        response.raise_for_status()
        return await response.json()


async def following(session, credentials):
    account = await get(session, AUTH + "validate", credentials)
    if (
        account["client_id"] != credentials["client_id"]
        or SCOPE not in account["scopes"]
    ):
        raise SignInRequired
    params = {"user_id": account["user_id"], "first": 100}
    streams = {}
    while True:
        page = await get(session, API + "streams/followed", credentials, params)
        for stream in page["data"]:
            streams[stream["user_id"]] = {
                "login": stream["user_login"],
                "name": stream["user_name"],
                "viewers": stream["viewer_count"],
            }
        cursor = page["pagination"].get("cursor")
        if not cursor:
            return streams
        params["after"] = cursor


async def avatar(session, url):
    try:
        parsed = urlsplit(url)
        if parsed.scheme != "https" or parsed.hostname != "static-cdn.jtvnw.net":
            return None
        async with session.get(url, allow_redirects=False) as response:
            if response.status != 200:
                return None
            data = bytearray()
            async for chunk in response.content.iter_chunked(65536):
                data.extend(chunk)
                if len(data) > 1024 * 1024:
                    return None
        with Image.open(io.BytesIO(data), formats=["PNG", "JPEG", "WEBP"]) as image:
            if max(image.size) > 1024:
                return None
            small = ImageOps.fit(
                image.convert("RGBA"), (32, 32), Image.Resampling.LANCZOS
            )
            pixels = small.convert("RGBa").tobytes("raw", "BGRa")
            return base64.b64encode(pixels).decode("ascii")
    except (OSError, ValueError, Image.DecompressionBombError, aiohttp.ClientError):
        return None


async def profiles(session, credentials, streams):
    ids = list(streams)
    for start in range(0, len(ids), 100):
        params = [("id", uid) for uid in ids[start : start + 100]]
        users = await get(session, API + "users", credentials, params)
        for user in users["data"]:
            streams[user["id"]]["image"] = user["profile_image_url"]


async def add_avatars(session, streams):
    by_url = {}
    for stream in streams.values():
        url = stream.get("image")
        if isinstance(url, str) and url:
            by_url.setdefault(url, []).append(stream)
    try:
        cache = json.loads(CACHE.read_text())
    except (OSError, ValueError):
        cache = {}
    if not isinstance(cache, dict):
        cache = {}
    updated = {url: cache[url] for url in by_url if cache.get(url)}

    async def download(url):
        pixels = await avatar(session, url)
        if pixels:
            updated[url] = pixels

    try:
        await asyncio.gather(*(download(url) for url in by_url if url not in updated))
    finally:
        for url, pixels in updated.items():
            for stream in by_url[url]:
                stream["avatar"] = pixels
        if updated != cache:
            CACHE.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=CACHE.parent) as directory:
                temporary = Path(directory) / CACHE.name
                temporary.write_text(json.dumps(updated))
                temporary.replace(CACHE)


def helium():
    script = Path(__file__).with_name("helium.js")
    if not script.is_file():
        raise SignInRequired
    result = subprocess.run(
        ["browse", "execute", "--file", script, "--timeoutMs", "7500"],
        capture_output=True,
        check=True,
    )
    page = json.loads(result.stdout.splitlines()[0])
    if page.get("signedOut"):
        raise SignInRequired
    if page.get("offline"):
        return None
    return {stream["login"]: stream for stream in page["streams"]}


async def authorized_streams(session):
    saved = keyring.get_password(SERVICE, "twitch")
    if not saved:
        raise SignInRequired
    credentials = json.loads(saved)
    try:
        streams = await following(session, credentials)
    except aiohttp.ClientResponseError as error:
        if error.status != 401:
            raise
        client_id = credentials["client_id"]
        tokens = await post(
            session,
            "token",
            client_id=client_id,
            grant_type="refresh_token",
            refresh_token=credentials["refresh_token"],
        )
        credentials = save(client_id, tokens)
        streams = await following(session, credentials)
    return credentials, streams


async def collect(session):
    deadline = asyncio.get_running_loop().time() + 8
    try:
        async with asyncio.timeout_at(deadline):
            credentials, streams = await authorized_streams(session)
    except SignInRequired:
        credentials = None
        streams = helium()
        if streams is None:
            return {"offline": True}
    try:
        async with asyncio.timeout_at(deadline):
            if credentials:
                await profiles(session, credentials, streams)
            await add_avatars(session, streams)
    except (aiohttp.ClientError, OSError, ValueError, KeyError):
        print("Twitch avatars unavailable", file=sys.stderr)
    return {"streams": sorted(streams.values(), key=lambda stream: -stream["viewers"])}


async def main():
    os.umask(0o077)
    async with aiohttp.ClientSession(
        timeout=aiohttp.ClientTimeout(total=6),
        connector=aiohttp.TCPConnector(limit_per_host=6),
    ) as session:
        if len(sys.argv) == 2:
            await connect(session, sys.argv[1])
            return
        try:
            print(json.dumps(await collect(session)))
        except SignInRequired:
            print(json.dumps({"signedOut": True}))


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except SignInRequired:
        sys.exit(
            "Twitch authorization failed. Check the public Client ID and try again."
        )
    except (
        aiohttp.ClientError,
        OSError,
        ValueError,
        KeyError,
        keyring.errors.KeyringError,
        subprocess.CalledProcessError,
    ) as error:
        sys.exit(f"Twitch unavailable: {type(error).__name__}")
