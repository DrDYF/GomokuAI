"""15 路自由规则。黑先，长连获胜，成五后不得续下。"""
import json
from pathlib import Path

SIZE = 15


def point(value):
    if not isinstance(value, (list, tuple)) or len(value) != 2 or any(
            type(i) is not int or not 0 <= i < SIZE for i in value):
        raise ValueError(f"invalid coordinate: {value!r}")
    return tuple(value)


class Position:
    def __init__(self, moves=()):
        self.moves, self.cells, self.result = [], {}, None
        for move in moves:
            self.play(move)

    def play(self, move):
        x, y = p = point(move)
        if self.result or p in self.cells:
            raise ValueError(f"occupied point or terminal board: {p}")
        side = len(self.moves) % 2
        self.moves.append(p)
        self.cells[p] = side
        for dx, dy in ((1, 0), (0, 1), (1, 1), (1, -1)):
            count = 1
            for sign in (-1, 1):
                i = 1
                while self.cells.get((x+dx*i*sign, y+dy*i*sign)) == side:
                    count += 1
                    i += 1
            if count >= 5:
                self.result = ("black", "white")[side]
                break
        if self.result is None and len(self.moves) == SIZE**2:
            self.result = "draw"


def openings(path):
    data = json.loads(Path(path).read_text(encoding="utf-8-sig"))
    seen = set()
    if not isinstance(data, list) or not data:
        raise ValueError("empty or invalid opening set")
    for row in data:
        name = row["id"]
        if not isinstance(name, str) or not name or name in seen or not row.get("family"):
            raise ValueError("invalid opening id/family")
        seen.add(name)
        if Position(row["moves"]).result:
            raise ValueError(f"opening already terminal: {name}")
    return data
