#!/usr/bin/env python3
"""Check config/games.json, and that the README's table and the issue forms match it.

With --write the table is brought up to date instead.
"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BEGIN, END = "<!-- games: made by scripts/check-games.py --write -->", "<!-- /games -->"
SETUPS = {None, "css-2017", "older-shaders"}


def problems(catalog):
    games = catalog["games"]
    for field in ("id", "name", "appID"):
        values = [game[field] for game in games]
        yield from (f"{field} {value} is there twice" for value in {v for v in values if values.count(v) > 1})
    for game in games:
        name = game["id"]
        if game["engine"] not in ("goldsrc", "source"):
            yield f"{name}: unknown engine {game['engine']}"
        if game.get("setup") not in SETUPS:
            yield f"{name}: unknown setup {game['setup']}"
        if game["online"] != ("network" in game):
            yield f"{name}: a game has network settings if it is played online, and only then"
        if game.get("network") not in {None, *catalog["network"]}:
            yield f"{name}: unknown network settings {game['network']}"
    for name in catalog["network"]:
        if all(game.get("network") != name for game in games):
            yield f"no game uses the network settings {name}"


def table(catalog):
    lines = ["| Game | Tested | FPS on an M1 Pro |", "|---|---|---|"]
    for game in catalog["games"]:
        older = " \\*" if game.get("setup") else ""
        lines.append(f"| {game['name']}{older} | {game['summary']} | {game['fps']} |")
    return "\n".join(lines)


def main():
    catalog = json.loads((ROOT / "config/games.json").read_text())
    found = list(problems(catalog))
    readme = ROOT / "README.md"
    before, rest = readme.read_text().split(BEGIN)
    after = rest.split(END)[1]
    text = f"{before}{BEGIN}\n{table(catalog)}\n{END}{after}"
    if "--write" in sys.argv[1:]:
        readme.write_text(text)
    elif text != readme.read_text():
        found.append("the table in README.md is old: run scripts/check-games.py --write")
    for name in ("bug_report.yml", "feature_request.yml"):
        form = (ROOT / ".github/ISSUE_TEMPLATE" / name).read_text()
        found += [f"{game['name']} is missing in {name}" for game in catalog["games"] if f'- "{game["name"]}"\n' not in form]
    for problem in found:
        print(f"games.json: {problem}", file=sys.stderr)
    return bool(found)


if __name__ == "__main__":
    sys.exit(main())
