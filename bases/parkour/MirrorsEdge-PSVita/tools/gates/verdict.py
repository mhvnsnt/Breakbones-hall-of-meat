"""What every gate prints: green, grey and red items, each with a reason code."""


class Verdict:
    """Collects items. Grey means not run, unknown or unproved; it is never green.
    `accepted` holds the red items that a person took by name: they are counted apart and always shown in full."""

    def __init__(self):
        self.reds, self.greys, self.greens, self.accepted = {}, {}, {}, []
        self.said = {}  # {(code, item): every different detail of a red item}

    def red(self, code, item, detail=""):
        """Two faults of one name, such as two functions of one name in a file, are one item with both details."""
        said = self.said.setdefault((code, str(item)), [])
        if detail and detail not in said:
            said.append(detail)
        self.reds.setdefault(code, {})[str(item)] = "; ".join(said)

    def grey(self, code, item, detail=""):
        self.greys.setdefault(code, {}).setdefault(str(item), detail)

    def green(self, code, count=1):
        self.greens[code] = self.greens.get(code, 0) + count

    def merge(self, other):
        for add, theirs in ((self.red, other.reds), (self.grey, other.greys)):
            for code, items in theirs.items():
                for item, detail in items.items():
                    add(code, item, detail)
        for code, count in other.greens.items():
            self.green(code, count)
        self.accepted += other.accepted

    def show(self, out=print, limit=None):
        """`limit` cuts the lists of grey items, never those of red ones."""
        for code, count in sorted(self.greens.items()):
            out(f"ok    {code} {count}")
        for word, group in (("grey", self.greys), ("RED", self.reds)):
            for code, items in sorted(group.items()):
                out(f"{word:<5} {code} {len(items)}")
                shown = sorted(items.items())[:limit if word == "grey" else None]
                for item, detail in shown:
                    out(f"        {item}" + (f": {detail}" if detail else ""))
                if len(shown) < len(items):
                    out(f"        and {len(items) - len(shown)} more")
        if self.accepted:
            out(f"NAMED accepted-by-name {len(self.accepted)}")
            for line in self.names():
                out("        " + line)
        reds, greys = (sum(len(v) for v in g.values()) for g in (self.reds, self.greys))
        named = f"{len(self.accepted)} accepted by name, " if self.accepted else ""
        out(f"{reds} red, {named}{greys} grey, {sum(self.greens.values())} green")

    def names(self):
        return [f"{a['code']} {a['item']}: {a['detail']}. Accepted by {a['by']} on {a['date']}: {a['reason']}. Repair: {a['repair']}"
                for a in self.accepted]

    @property
    def code(self):
        return 1 if self.reds else 0
