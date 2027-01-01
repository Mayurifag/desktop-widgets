import asyncio
import bisect
import io
import json
import re
import secrets
import socket
import sys
import tempfile
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path

import aiohttp
from PIL import Image, ImageDraw, ImageFont, ImageSequence

EMOJI = re.compile(r"([\U0001F300-\U0001FAFF\u2600-\u27BF]\ufe0f?)")
WIDTH, ROWS, LINE = 440, 12, 28


@dataclass
class Message:
    name: str
    color: str
    text: str
    native: dict
    id: str
    user: str
    expires: float


def parse_message(tags, login, text):
    native = {}
    for group in tags.get("emotes", "").split("/"):
        match = re.match(r"([\w-]+):(\d+)-(\d+)", group, re.ASCII)
        if match:
            code = text[int(match[2]) : int(match[3]) + 1]
            native[code] = (
                f"https://static-cdn.jtvnw.net/emoticons/v2/{match[1]}/default/dark/2.0"
            )
    color = tags.get("color", "")
    if not re.fullmatch("#[0-9a-fA-F]{6}", color):
        color = "#BB99FF"
    bgr = "".join(
        f"{80 + int(color[i : i + 2], 16) * 175 // 255:02X}" for i in (5, 3, 1)
    )
    return Message(
        tags.get("display-name") or login,
        bgr,
        text.removeprefix("\x01ACTION ").removesuffix("\x01"),
        native,
        tags.get("id"),
        tags.get("user-id"),
        time.monotonic() + 15,
    )


def emote_urls(provider, data):
    if provider == "7TV":
        for item in (data.get("emote_set") or data).get("emotes", []):
            yield item["name"], f"https://cdn.7tv.app/emote/{item['id']}/2x.webp"
    elif provider == "BTTV":
        if isinstance(data, dict):
            data = data["channelEmotes"] + data["sharedEmotes"]
        for item in data:
            yield item["code"], f"https://cdn.betterttv.net/emote/{item['id']}/2x"
    else:
        for key in data.get("default_sets", data["sets"]):
            for item in data["sets"][str(key)]["emoticons"]:
                sizes = item.get("animated") or item["urls"]
                size = "2" if "2" in sizes else "1"
                url = sizes[size]
                if url.startswith("https://cdn.frankerfacez.com/"):
                    yield item["name"], url


@dataclass
class Sprite:
    path: Path
    width: int
    height: int
    ends: list

    def frame(self, now):
        if len(self.ends) == 1:
            return 0
        return bisect.bisect_right(self.ends, now % self.ends[-1])


def draw_emoji(text, path):
    font = ImageFont.truetype("/System/Library/Fonts/Apple Color Emoji.ttc", 64)
    with Image.new("RGBA", (64, 64)) as image:
        ImageDraw.Draw(image).text((0, 0), text, font=font, embedded_color=True)
        path.write_bytes(image.convert("RGBa").tobytes("raw", "BGRa"))
    return Sprite(path, 64, 64, [0])


def decode(data, path):
    ends = []
    elapsed = 0
    with Image.open(io.BytesIO(data), formats=["PNG", "GIF", "WEBP"]) as image:
        if image.width > 512 or image.height > 256:
            raise ValueError("Oversized emote")
        image_size = (min(192, max(1, round(56 * image.width / image.height))), 56)
        with path.open("wb") as file:
            for frame in ImageSequence.Iterator(image):
                pixels = frame.convert("RGBA").resize(image_size)
                file.write(pixels.convert("RGBa").tobytes("raw", "BGRa"))
                elapsed += max(20, frame.info.get("duration") or 100)
                ends.append(elapsed / 1000)
                if file.tell() >= 4 * 1024 * 1024 or len(ends) >= 240:
                    break
    return Sprite(path, *image_size, ends)


class Emotes:
    def __init__(self, session, directory, redraw):
        self.session = session
        self.directory = directory
        self.redraw = redraw
        self.global_urls = {}
        self.channel_urls = {}
        self.sprites = {}
        self.loading = set()
        self.queue = asyncio.Queue(48)

    async def fetch(self, provider, url):
        try:
            async with self.session.get(url) as response:
                if response.status == 404:
                    return {}
                response.raise_for_status()
                data = await response.json(content_type=None)
                return dict(emote_urls(provider, data))
        except (
            aiohttp.ClientError,
            TimeoutError,
            ValueError,
            KeyError,
            TypeError,
            AttributeError,
        ) as e:
            print(f"{provider} emotes: {e}", file=sys.stderr)
            return {}

    async def load(self, room=None):
        urls = {
            "7TV": "https://7tv.io/v3/"
            + (f"users/twitch/{room}" if room else "emote-sets/global"),
            "BTTV": "https://api.betterttv.net/3/cached/"
            + (f"users/twitch/{room}" if room else "emotes/global"),
            "FFZ": "https://api.frankerfacez.com/v1/"
            + (f"room/id/{room}" if room else "set/global"),
        }
        target = self.channel_urls if room else self.global_urls
        sets = await asyncio.gather(*(self.fetch(k, v) for k, v in urls.items()))
        for emotes in reversed(sets):
            target.update(emotes)
        self.redraw.set()

    def lookup(self, message, word):
        url = (
            message.native.get(word)
            or self.channel_urls.get(word)
            or self.global_urls.get(word)
            or (word if EMOJI.fullmatch(word) else None)
        )
        if not url:
            return None
        if url in self.sprites:
            sprite = self.sprites.pop(url)
            self.sprites[url] = sprite
            return sprite
        if url not in self.loading and not self.queue.full():
            self.loading.add(url)
            self.queue.put_nowait(url)
        return None

    async def download(self, url, path):
        if EMOJI.fullmatch(url):
            return await asyncio.to_thread(draw_emoji, url, path)
        async with self.session.get(url, allow_redirects=False) as response:
            if response.status != 200:
                raise ValueError(f"HTTP {response.status}")
            data = bytearray()
            async for chunk in response.content.iter_chunked(65536):
                data.extend(chunk)
                if len(data) > 2 * 1024 * 1024:
                    raise ValueError("Oversized emote file")
        return await asyncio.to_thread(decode, data, path)

    async def worker(self):
        while True:
            url = await self.queue.get()
            path = self.directory / secrets.token_hex(8)
            try:
                sprite = await self.download(url, path)
            except (
                aiohttp.ClientError,
                TimeoutError,
                OSError,
                ValueError,
                SyntaxError,
                Image.DecompressionBombError,
            ) as e:
                print(f"Emote image: {e}", file=sys.stderr)
                path.unlink(missing_ok=True)
                sprite = None
            self.loading.remove(url)
            self.sprites[url] = sprite
            if len(self.sprites) > 96:
                old = self.sprites.pop(next(iter(self.sprites)))
                if old:
                    old.path.unlink()
            self.redraw.set()


def ass(text):
    return text.replace("\\", "\\\u2060").replace("{", "\\{").replace("}", "\\}")


class Chat:
    def __init__(self, writer, session, directory):
        self.writer = writer
        self.session = session
        self.redraw = asyncio.Event()
        self.emotes = Emotes(session, directory, self.redraw)
        self.messages = deque(maxlen=20)
        self.font = ImageFont.truetype(
            "/System/Library/Fonts/Supplemental/Arial Unicode.ttf", 20
        )
        self.width = self.height = 0
        self.x, self.y = 0.97, 0.87
        self.zoom = 1
        self.mouse = (0, 0)
        self.drag = None
        self.visible = True
        self.status = ""
        self.icons = []
        self.frames = {}

    def send(self, *command):
        if self.writer.is_closing():
            raise ConnectionResetError("mpv disconnected")
        self.writer.write((json.dumps({"command": command}) + "\n").encode())

    def notice(self, text):
        self.status = text
        self.redraw.set()

    def receive(self, line):
        raw, _, command = line.partition(" ")
        if not raw.startswith("@"):
            return None
        tags = dict(field.split("=", 1) for field in raw[1:].split(";") if "=" in field)
        header, _, text = command.partition(" :")
        parts = header.split()
        if len(parts) < 3:
            return None
        if parts[1] == "ROOMSTATE":
            return tags.get("room-id")
        if parts[1] == "PRIVMSG":
            login = parts[0][1:].partition("!")[0]
            self.messages.append(parse_message(tags, login, text))
        elif parts[1] == "CLEARMSG":
            keep = [m for m in self.messages if m.id != tags.get("target-msg-id")]
            self.messages = deque(keep, maxlen=20)
        elif parts[1] == "CLEARCHAT":
            user = tags.get("target-user-id")
            keep = [m for m in self.messages if user and m.user != user]
            self.messages = deque(keep, maxlen=20)
        else:
            return None
        self.redraw.set()
        return None

    async def connect(self, channel, room_id):
        while True:
            self.notice("Connecting to Twitch chat…")
            try:
                async with self.session.ws_connect(
                    "wss://irc-ws.chat.twitch.tv:443", heartbeat=60
                ) as ws:
                    for line in (
                        "CAP REQ :twitch.tv/tags twitch.tv/commands",
                        "PASS SCHMOOPIIE",
                        f"NICK justinfan{secrets.randbelow(900000) + 100000}",
                        f"JOIN #{channel}",
                    ):
                        await ws.send_str(line + "\r\n")
                    async for packet in ws:
                        if packet.type != aiohttp.WSMsgType.TEXT:
                            break
                        for line in packet.data.split("\r\n"):
                            if line.startswith("PING "):
                                await ws.send_str("PONG :tmi.twitch.tv\r\n")
                            if line == ":tmi.twitch.tv RECONNECT":
                                await ws.close()
                                break
                            room = self.receive(line)
                            if room and room.isdecimal():
                                self.notice("")
                                if not room_id.done():
                                    self.send(
                                        "show-text", f"#{channel} chat · F10", 1800
                                    )
                                    room_id.set_result(room)
            except (aiohttp.ClientError, TimeoutError, OSError) as e:
                print(f"Twitch chat: {e}", file=sys.stderr)
            self.notice("Twitch chat disconnected · retrying")
            await asyncio.sleep(5)

    async def load_channel(self, room_id):
        await self.emotes.load(await room_id)

    def input(self, event):
        args = event.get("args", [])
        if args == ["chat-toggle"]:
            self.visible = not self.visible
            self.send("show-text", "Chat on" if self.visible else "Chat off", 800)
        elif args in (["chat-grow"], ["chat-shrink"]):
            self.zoom = min(
                1.8, max(0.65, self.zoom + (0.1 if args[0] == "chat-grow" else -0.1))
            )
        elif args[:2] == ["key-binding", "chat-drag"]:
            self.drag = (
                (*self.mouse, self.x, self.y) if args[2].startswith("d") else None
            )
        elif event.get("name") == "mouse-pos" and event.get("data"):
            pos = event["data"]
            self.mouse = pos["x"], pos["y"]
            if not self.drag or not self.width or not self.height:
                return
            x, y, left, top = self.drag
            dx = (self.mouse[0] - x) / (self.width - WIDTH * self.scale)
            dy = (self.mouse[1] - y) / (self.height - ROWS * LINE * self.scale)
            self.x = min(1, max(0, left + dx))
            self.y = min(1, max(0, top + dy))
        elif event.get("name") == "osd-dimensions" and event.get("data"):
            size = event["data"]
            self.width, self.height = size["w"], size["h"]
        else:
            return
        self.redraw.set()

    @property
    def scale(self):
        return min(
            self.width / 560,
            self.height / 400,
            max(0.7, self.height / 1080) * self.zoom,
        )

    def words(self, message):
        yield message.name + ":", None, message.color
        available = 64 - len(self.icons)
        for token in message.text.split():
            for word in filter(None, EMOJI.split(token)):
                sprite = self.emotes.lookup(message, word) if available else None
                if sprite:
                    available -= 1
                if not sprite and self.font.getlength(word) > WIDTH:
                    part = ""
                    size = 0
                    for char in word:
                        w = self.font.getlength(char)
                        if size + w > WIDTH:
                            yield part, None, "FFFFFF"
                            part = ""
                            size = 0
                        part += char
                        size += w
                    word = part
                yield word, sprite, "FFFFFF"

    def layout(self, now):
        self.icons = []
        if not self.visible or not self.width or not self.height:
            self.send("osd-overlay", 1, "none", "")
            return
        scale = self.scale
        width, height = self.width / scale, self.height / scale
        left = round((width - WIDTH) * self.x)
        top = round((height - ROWS * LINE) * self.y)
        lines = []
        limit = ROWS - bool(self.status)
        for message in reversed(self.messages):
            rows = [[]]
            x = 0
            alpha = max(0, round(255 * (1 - (message.expires - now))))
            for word, sprite, color in self.words(message):
                size = (
                    round(26 * sprite.width / sprite.height)
                    if sprite
                    else self.font.getlength(word)
                )
                if x and x + size > WIDTH:
                    rows.append([])
                    x = 0
                rows[-1].append((round(x), word, sprite, color, size))
                x += size + 7
            for row in reversed(rows):
                y = top + LINE * (ROWS - 1 - len(lines))
                parts = []
                for x, word, sprite, color, size in row:
                    if sprite:
                        self.icons.append(
                            (
                                sprite,
                                round((left + x) * scale),
                                round(y * scale),
                                round(size * scale),
                                round(26 * scale),
                            )
                        )
                    else:
                        parts.append(
                            rf"{{\an7\pos({left + x},{y})\fnArial\fs22\bord2\shad0\q2\alpha&H{alpha:02X}&\1c&H{color}&}}{ass(word)}"
                        )
                lines.append("\n".join(parts))
                if len(lines) == limit:
                    break
            if len(lines) == limit:
                break
        if self.status:
            lines.append(rf"{{\an7\pos({left},{top})\fs21\bord2\shad0}}{self.status}")
        self.send(
            "osd-overlay",
            1,
            "ass-events",
            "\n".join(lines),
            round(width),
            round(height),
        )

    def animate(self, now):
        active = {}
        animated = False
        for index, (sprite, x, y, width, height) in enumerate(self.icons):
            animated |= len(sprite.ends) > 1
            offset = sprite.frame(now) * sprite.width * sprite.height * 4
            active[index] = (sprite.path, offset, x, y, width, height)
            if active[index] != self.frames.get(index):
                self.send(
                    "overlay-add",
                    index,
                    x,
                    y,
                    str(sprite.path),
                    offset,
                    "bgra",
                    sprite.width,
                    sprite.height,
                    sprite.width * 4,
                    width,
                    height,
                )
        for index in self.frames.keys() - active.keys():
            self.send("overlay-remove", index)
        self.frames = active
        return animated

    async def render(self):
        while True:
            now = time.monotonic()
            while self.messages and self.messages[0].expires <= now:
                self.messages.popleft()
                self.redraw.set()
            remaining = self.messages[0].expires - now if self.messages else None
            fading = self.visible and remaining is not None and remaining <= 1
            if self.redraw.is_set() or fading:
                self.redraw.clear()
                self.layout(now)
            animated = self.animate(now)
            await self.writer.drain()
            delay = 1 / 24 if animated or fading else remaining
            if not animated and self.visible and remaining and remaining > 1:
                delay = remaining - 1
            try:
                await asyncio.wait_for(self.redraw.wait(), delay)
            except TimeoutError:
                pass
            else:
                await asyncio.sleep(max(0, now + 1 / 24 - time.monotonic()))

    async def run(self, reader):
        self.send("get_property", "options/script-opts")
        async for line in reader:
            event = json.loads(line)
            if "data" in event:
                channel = event["data"].get("twitch_channel", "")
                break
        else:
            return
        if not re.fullmatch("[a-z0-9_]{1,25}", channel):
            return
        self.send("observe_property", 1, "osd-dimensions")
        self.send("observe_property", 2, "mouse-pos")
        self.send("keybind", "F10", "script-message chat-toggle")
        self.send("keybind", "Shift+MBTN_LEFT", "script-binding chat-drag")
        self.send("keybind", "Shift+WHEEL_UP", "script-message chat-grow")
        self.send("keybind", "Shift+WHEEL_DOWN", "script-message chat-shrink")
        room_id = asyncio.get_running_loop().create_future()
        async with asyncio.TaskGroup() as group:
            tasks = [
                group.create_task(self.connect(channel, room_id)),
                group.create_task(self.load_channel(room_id)),
                group.create_task(self.emotes.load()),
                group.create_task(self.render()),
                *(group.create_task(self.emotes.worker()) for _ in range(3)),
            ]
            async for line in reader:
                event = json.loads(line)
                if event.get("event") == "shutdown":
                    break
                if event.get("error", "success") != "success":
                    print(f"mpv chat: {event['error']}", file=sys.stderr)
                self.input(event)
            for task in tasks:
                task.cancel()


async def main(directory):
    fd = int(sys.argv[1].removeprefix("--mpv-ipc-fd="))
    reader, writer = await asyncio.open_connection(sock=socket.socket(fileno=fd))
    try:
        async with aiohttp.ClientSession(
            timeout=aiohttp.ClientTimeout(total=10)
        ) as session:
            try:
                await Chat(writer, session, directory).run(reader)
            except* ConnectionError:
                pass
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except ConnectionError:
            pass


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="mpv-chat-") as directory:
        asyncio.run(main(Path(directory)))
