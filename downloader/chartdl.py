#!/usr/bin/env python3
"""Download SUS charts and BGM for the native Linux build."""

import argparse
from http.client import HTTPException
import json
from pathlib import Path
import re
import sys
from tempfile import NamedTemporaryFile
from urllib.error import HTTPError
from urllib.request import Request, urlopen


ROOT = Path(__file__).resolve().parents[1]
MIRROR = "https://storage.sekai.best"
DIFFICULTIES = ("easy", "normal", "hard", "expert", "master")
# The mirror expects the same User-Agent and Accept headers as for chartdl.exe.
HEADERS = {
    "User-Agent": "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                  "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
    "Accept": "*/*",
}
SUS_NOTES = re.compile(rb"^#[0-9]{3}[1-5][0-9a-z]{1,2}:\s*[0-9a-z]{2}", re.I | re.M)


def load_table(name):
    with (ROOT / (name + ".json")).open(encoding="utf-8") as source:
        return json.load(source)


def write_file(path, data):
    temp = None
    try:
        with NamedTemporaryFile(dir=path.parent, prefix=path.name + ".", suffix=".part",
                                delete=False) as output:
            temp = Path(output.name)
            output.write(data)
        temp.replace(path)
    finally:
        if temp is not None:
            temp.unlink(missing_ok=True)


def fetch(url):
    for attempt in range(2):
        try:
            with urlopen(Request(url, headers=HEADERS), timeout=30) as response:
                return response.read()
        except (OSError, HTTPException) as error:
            if attempt or (isinstance(error, HTTPError) and error.code < 500):
                raise


def download(path, urls, valid, optional=False):
    if path.is_file() and path.stat().st_size:
        print(f"[skip] {path.name}")
        return True
    errors = []
    for url in urls:
        try:
            data = fetch(url)
        except (OSError, HTTPException) as error:
            errors.append(f"{url}: {error}")
            continue
        if not valid(data):
            errors.append(f"{url}: 文件格式不正确")
            continue
        write_file(path, data)
        print(f"[ok]   {path.name}")
        return True
    level = "warn" if optional else "fail"
    for error in errors:
        print(f"[{level}] {path.name}: {error}", file=sys.stderr)
    return False


def is_mp3(data):
    return len(data) >= 10 and (data.startswith(b"ID3") or
                                (data[0] == 0xff and data[1] & 0xe0 == 0xe0))


def download_song(song, diffs, out):
    music_id = song["id"]
    key = str(music_id)
    stem = f"{music_id:04d}"
    server = "cn" if music_id >= 10000 else "jp"
    base = f"{MIRROR}/sekai-{server}-assets/music"
    if diffs == "all":
        levels = load_table("music-levels").get(key, [])
        diffs = [diff for diff, level in zip(DIFFICULTIES, levels) if level > 0] or DIFFICULTIES
    else:
        diffs = tuple(dict.fromkeys(diffs.split(",")))

    out.mkdir(parents=True, exist_ok=True)
    print(f"{stem}  {song['title']}  →  {out}")
    charts = [download(out / f"{stem}_{diff}.sus",
                       [f"{base}/music_score/{stem}_01/{diff}.txt"], SUS_NOTES.search)
              for diff in diffs]
    if not any(charts):
        return False

    vocals = load_table("music-vocals").get(key, [])
    vocals = sorted(vocals, key=lambda version: version["type"] != "sekai")
    assets = list(dict.fromkeys(version["asset"] for version in vocals if version["asset"]))
    if not assets:
        assets = [f"se_{stem}_01", f"{stem}_01", f"vs_{stem}_01"]
    audio_ok = download(out / f"{stem}.mp3",
                        [f"{base}/long/{asset}/{asset}.mp3" for asset in assets], is_mp3)

    jacket = song.get("assetbundleName")
    if jacket:
        download(out / f"{stem}.png", [f"{base}/jacket/{jacket}/{jacket}.png"],
                 lambda data: data.startswith(b"\x89PNG\r\n\x1a\n"), optional=True)

    sidecar = out / f"{stem}.json"
    if not sidecar.exists():
        metadata = {field: song[field] for field in
                    ("title", "lyricist", "composer", "arranger", "fillerSec") if song.get(field)}
        metadata["artist"] = song.get("composer") or song.get("lyricist", "")
        write_file(sidecar, (json.dumps(metadata, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))
    return all(charts) and audio_ok


def main():
    parser = argparse.ArgumentParser(description="下载 CppSekai 谱面、BGM 和曲绘（Linux）")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--list", metavar="关键词", nargs="?", const="", help="按 ID、歌名或别名查歌")
    action.add_argument("--download", metavar="ID", type=int, help="下载指定 ID 的歌曲")
    parser.add_argument("--diffs", default="all", metavar="难度",
                        help="默认 all（全部难度），或逗号分隔：" + ",".join(DIFFICULTIES))
    parser.add_argument("--out", type=Path, default=ROOT / "charts", help="输出目录（默认项目的 charts/）")
    args = parser.parse_args()
    if args.diffs != "all" and not set(args.diffs.split(",")).issubset(DIFFICULTIES):
        parser.error("--diffs 需要 all 或以下难度（逗号分隔）：" + ",".join(DIFFICULTIES))

    try:
        songs = {}
        for song in load_table("musics"):
            songs.setdefault(song["id"], song)
        if args.list is not None:
            query = args.list.casefold().strip()
            aliases = load_table("music-aliases")
            matches = False
            for music_id, song in sorted(songs.items()):
                names = [song["title"], song.get("pronunciation", ""), *aliases.get(str(music_id), [])]
                if query.lstrip("0") == str(music_id) or any(query in name.casefold() for name in names):
                    print(f"{music_id:04d}  {song['title']}")
                    matches = True
            if not matches:
                print(f"找不到曲目：{args.list}", file=sys.stderr)
            return 0 if matches else 1
        if args.download not in songs:
            parser.error(f"找不到曲目 ID {args.download}；请用 --list 查歌")
        return 0 if download_song(songs[args.download], args.diffs, args.out) else 1
    except (OSError, ValueError) as error:
        print(f"[fail] {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
