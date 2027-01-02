#!/usr/bin/env python3
"""Replay cooked GFx movies and write a typed callback trace as JSON Lines."""

import argparse
from itertools import zip_longest
import json
from pathlib import Path
import struct
import sys
import zlib

from avm import OPCODES
from movie import Movie
from player import Player, json_equal


def load_json(path):
    def invalid_constant(value):
        raise ValueError(f"{path}: invalid JSON number {value}")

    with Path(path).open(encoding="utf-8") as file:
        return json.load(file, parse_constant=invalid_constant)


def trace_line(event):
    return json.dumps(event, ensure_ascii=True, separators=(",", ":"), allow_nan=False)


def validate(movie):
    extra = set(movie.opcodes()) - OPCODES.keys()
    if extra:
        names = ", ".join(f"0x{value:02x}" for value in sorted(extra))
        raise ValueError(f"{movie.path}: unsupported opcodes: {names}")


class Session:
    def __init__(self, movies, imports, responses=None, variables=None, seed=1):
        self.movies = movies
        self.imports = imports
        self.responses = responses or {}
        self.variables = variables or {}
        self.seed = seed
        self.tick = 0
        self.players = {}
        self.origins = {}
        self.trace = []

    def collect(self, ident):
        player = self.players[ident]
        origin = self.origins[ident]
        self.trace.extend({**event, "tick": event["tick"] + origin, "movie": ident}
                          for event in player.events)
        player.events.clear()

    def advance_to(self, tick):
        if type(tick) is not int or tick < self.tick:
            raise ValueError(f"invalid or out-of-order scenario tick: {tick}")
        while self.tick < tick:
            self.tick += 1
            for ident, player in self.players.items():
                player.advance()
                self.collect(ident)

    def act(self, event):
        self.advance_to(event["tick"])
        ident, op = event["movie"], event["op"]
        if op == "open":
            if ident in self.players:
                raise ValueError(f"movie instance {ident!r} is already open")
            movie = self.movies[event.get("asset", ident)]
            self.players[ident] = Player(movie, self.imports, dict(self.responses), self.seed,
                                         self.variables)
            self.origins[ident] = self.tick
        else:
            player = self.players[ident]
            if op == "key":
                player.key(event["edge"], event["code"])
            elif op == "invoke":
                player.call_named(event["method"], player.root,
                                  [player.from_json(arg) for arg in event.get("args", [])])
            elif op == "respond":
                player.responses.update(event["responses"])
            elif op == "close":
                del self.players[ident]
                del self.origins[ident]
                return
            else:
                raise ValueError(f"unknown scenario operation {op!r}")
        self.collect(ident)


def replay(scenario_path):
    scenario_path = Path(scenario_path)
    spec = load_json(scenario_path)
    movies = {name: Movie(scenario_path.parent / path) for name, path in spec["movies"].items()}
    for movie in movies.values():
        validate(movie)
    imports = {url: movies[alias] for url, alias in spec.get("imports", {}).items()}
    session = Session(movies, imports, spec.get("responses"), spec.get("variables"), spec.get("seed", 1))
    for event in spec["events"]:
        session.act(event)
    session.advance_to(spec["end_tick"])
    return session


def read_trace(path):
    with path.open(encoding="utf-8") as file:
        for index, line in enumerate(file, 1):
            event = json.loads(line)
            if not isinstance(event, dict) or set(event) != {"tick", "movie", "channel", "name", "args"}:
                raise ValueError(f"{path}:{index}: expected one callback per line")
            yield event


def compare(oracle, native):
    for index, (expected, actual) in enumerate(zip_longest(read_trace(oracle), read_trace(native)), 1):
        if not json_equal(expected, actual):
            print(f"callback {index} differs", file=sys.stderr)
            print(f"oracle {trace_line(expected) if expected is not None else '<end>'}", file=sys.stderr)
            print(f"native {trace_line(actual) if actual is not None else '<end>'}", file=sys.stderr)
            return 1
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("replay", help="run a JSON scenario")
    run.add_argument("scenario", type=Path)
    run.add_argument("--diagnostics", action="store_true", help="report unresolved AVM calls on stderr")
    audit = commands.add_parser("audit", help="inventory bytecode and reject unsupported opcodes")
    audit.add_argument("movies", nargs="+", type=Path)
    diff = commands.add_parser("compare", help="compare ordered oracle and native traces")
    diff.add_argument("oracle", type=Path)
    diff.add_argument("native", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "replay":
            session = replay(args.scenario)
            for event in session.trace:
                print(trace_line(event))
            if args.diagnostics:
                for ident, player in session.players.items():
                    print(trace_line({"movie": ident, "unresolved": dict(player.missing),
                                      "executed": sum(player.ops.values())}), file=sys.stderr)
        elif args.command == "compare":
            return compare(args.oracle, args.native)
        else:
            found = set()
            for path in args.movies:
                movie = Movie(path)
                validate(movie)
                found.update(movie.opcodes())
            print(trace_line({"seen": len(found), "supported": len(OPCODES), "opcodes": [
                OPCODES[op] for op in sorted(found)
            ]}))
    except (ValueError, KeyError, TypeError, IndexError, OSError, struct.error, zlib.error) as error:
        parser.exit(1, f"ui oracle: {error}\n")


if __name__ == "__main__":
    sys.exit(main())
