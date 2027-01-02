"""PySide6 visual node-graph view of a PSG/RX2 object flow.

Objects and container machinery (type registry, subref table, arena header) are
nodes; decoded pointer fields are edges. Click a node to inspect its struct
fields; drag to rearrange; wheel to zoom; drag empty space to pan.
"""

import math
import sys

from PySide6 import QtCore, QtGui, QtWidgets

from .reader import PsgReader
from .graph import build_graph
from . import typeids


# Category -> (fill, border) colors for node styling.
CATEGORY_COLORS = {
    "core":         ("#2d3b4d", "#5b7fa6"),
    "baseresource": ("#3a3320", "#8a7a3c"),
    "graphics":     ("#1f3b2e", "#4fae7c"),
    "collision":    ("#3b2030", "#a64f7f"),
    "physics":      ("#3b2a1f", "#a6764f"),
    "pegasus":      ("#22304a", "#5f86c9"),
    "subref":       ("#402038", "#b25aa0"),
    "other":        ("#2b2b2b", "#777777"),
}

EDGE_COLORS = {
    "ref":      "#7fb2ff",
    "atom":     "#ffb45a",
    "baseres":  "#5fc7a0",
    "subref":   "#c07fd0",
    "typed":    "#556070",
    "contains": "#404650",
}


class NodeItem(QtWidgets.QGraphicsObject):
    moved = QtCore.Signal()

    WIDTH = 190

    def __init__(self, node):
        super().__init__()
        self.node = node
        self.edges = []
        self._title = node.label
        sub = typeids.type_name(node.type_id) if node.type_id is not None else node.category
        self._sub = f"0x{node.type_id:08X}" if node.type_id is not None else ""
        rows = 2
        if node.kind == "object":
            self._sub = f"size 0x{node.size:X}" + ("  [BR]" if node.is_base_resource else "")
            if not node.is_known:
                self._sub += "  ~generic"
        self._height = 46
        self.setFlags(
            QtWidgets.QGraphicsItem.ItemIsMovable
            | QtWidgets.QGraphicsItem.ItemIsSelectable
            | QtWidgets.QGraphicsItem.ItemSendsGeometryChanges
        )
        self.setZValue(2)

    def boundingRect(self):
        return QtCore.QRectF(0, 0, self.WIDTH, self._height)

    def center(self):
        return self.mapToScene(QtCore.QPointF(self.WIDTH / 2, self._height / 2))

    def border_toward(self, pt):
        """Point on this node's rectangle border along the ray from its center
        toward scene-point `pt` — lets edges attach anywhere around the block."""
        c = self.center()
        dx = pt.x() - c.x()
        dy = pt.y() - c.y()
        if dx == 0 and dy == 0:
            return c
        hw = self.WIDTH / 2
        hh = self._height / 2
        sx = hw / abs(dx) if dx != 0 else 1e12
        sy = hh / abs(dy) if dy != 0 else 1e12
        t = min(sx, sy)
        return QtCore.QPointF(c.x() + dx * t, c.y() + dy * t)

    def paint(self, p, opt, widget=None):
        fill, border = CATEGORY_COLORS.get(self.node.category, CATEGORY_COLORS["other"])
        r = self.boundingRect().adjusted(1, 1, -1, -1)
        path = QtGui.QPainterPath()
        path.addRoundedRect(r, 8, 8)
        p.setRenderHint(QtGui.QPainter.Antialiasing)
        p.fillPath(path, QtGui.QColor(fill))
        pen = QtGui.QPen(QtGui.QColor("#e8d060" if self.isSelected() else border))
        pen.setWidth(3 if self.isSelected() else 2)
        p.setPen(pen)
        p.drawPath(path)
        # title
        p.setPen(QtGui.QColor("#f2f2f2"))
        f = p.font(); f.setPointSize(9); f.setBold(True); p.setFont(f)
        p.drawText(QtCore.QRectF(8, 4, self.WIDTH - 16, 18),
                   QtCore.Qt.AlignVCenter | QtCore.Qt.AlignLeft, self._title)
        f.setBold(False); f.setPointSize(8); p.setFont(f)
        p.setPen(QtGui.QColor("#b8c0cc"))
        p.drawText(QtCore.QRectF(8, 24, self.WIDTH - 16, 16),
                   QtCore.Qt.AlignVCenter | QtCore.Qt.AlignLeft, self._sub)

    def itemChange(self, change, value):
        if change == QtWidgets.QGraphicsItem.ItemPositionHasChanged:
            for e in self.edges:
                e.update_path()
        return super().itemChange(change, value)


class EdgeItem(QtWidgets.QGraphicsItem):
    def __init__(self, src, dst, label, kind):
        super().__init__()
        self.src = src
        self.dst = dst
        self.label = label
        self.kind = kind
        self.color = QtGui.QColor(EDGE_COLORS.get(kind, "#888"))
        self.dashed = kind in ("typed", "contains", "baseres")
        self.no_arrow = kind in ("typed", "contains")
        self._path = QtGui.QPainterPath()
        self._end = QtCore.QPointF()
        self.setZValue(1)
        src.edges.append(self)
        dst.edges.append(self)
        self.update_path()

    def update_path(self):
        self.prepareGeometryChange()
        cs = self.src.center()
        cd = self.dst.center()
        # Lateral separation so reciprocal edges (A->B and B->A) don't overlap.
        dx, dy = cd.x() - cs.x(), cd.y() - cs.y()
        dist = math.hypot(dx, dy) or 1.0
        ux, uy = dx / dist, dy / dist
        px, py = -uy, ux  # perpendicular
        sep = 9.0 if self.src.node.id < self.dst.node.id else -9.0
        cs2 = QtCore.QPointF(cs.x() + px * sep, cs.y() + py * sep)
        cd2 = QtCore.QPointF(cd.x() + px * sep, cd.y() + py * sep)
        a = self.src.border_toward(cd2)
        b = self.dst.border_toward(cs2)
        # Control points pushed outward along the center line for a smooth curve.
        k = min(90.0, dist * 0.4)
        c1 = QtCore.QPointF(a.x() + ux * k + px * sep, a.y() + uy * k + py * sep)
        c2 = QtCore.QPointF(b.x() - ux * k + px * sep, b.y() - uy * k + py * sep)
        self._path = QtGui.QPainterPath(a)
        self._path.cubicTo(c1.x(), c1.y(), c2.x(), c2.y(), b.x(), b.y())
        self._end = b

    def boundingRect(self):
        return self._path.boundingRect().adjusted(-12, -12, 12, 12)

    def paint(self, p, opt, widget=None):
        p.setRenderHint(QtGui.QPainter.Antialiasing)
        pen = QtGui.QPen(self.color, 1.0 if self.dashed else 1.7)
        if self.dashed:
            pen.setStyle(QtCore.Qt.DashLine)
        p.setPen(pen)
        p.setBrush(QtCore.Qt.NoBrush)
        p.drawPath(self._path)
        # arrowhead at destination
        if not self.no_arrow:
            ang = math.atan2(self._end.y() - self._path.pointAtPercent(0.9).y(),
                             self._end.x() - self._path.pointAtPercent(0.9).x())
            size = 7.0
            p1 = self._end
            p2 = p1 + QtCore.QPointF(-size * math.cos(ang - 0.5), -size * math.sin(ang - 0.5))
            p3 = p1 + QtCore.QPointF(-size * math.cos(ang + 0.5), -size * math.sin(ang + 0.5))
            p.setBrush(self.color)
            p.drawPolygon(QtGui.QPolygonF([p1, p2, p3]))


class GraphView(QtWidgets.QGraphicsView):
    def __init__(self, scene):
        super().__init__(scene)
        self.setRenderHints(QtGui.QPainter.Antialiasing | QtGui.QPainter.SmoothPixmapTransform)
        self.setDragMode(QtWidgets.QGraphicsView.ScrollHandDrag)
        self.setTransformationAnchor(QtWidgets.QGraphicsView.AnchorUnderMouse)
        self.setBackgroundBrush(QtGui.QColor("#15181d"))

    def wheelEvent(self, ev):
        factor = 1.15 if ev.angleDelta().y() > 0 else 1 / 1.15
        self.scale(factor, factor)


class Inspector(QtWidgets.QWidget):
    def __init__(self):
        super().__init__()
        lay = QtWidgets.QVBoxLayout(self)
        lay.setContentsMargins(6, 6, 6, 6)
        self.title = QtWidgets.QLabel("Select a node")
        self.title.setStyleSheet("font-weight:bold;font-size:13px;padding:4px;")
        self.title.setWordWrap(True)
        lay.addWidget(self.title)
        self.tree = QtWidgets.QTreeWidget()
        self.tree.setColumnCount(4)
        self.tree.setHeaderLabels(["Offset", "Field", "Kind", "Value"])
        self.tree.setColumnWidth(0, 62)
        self.tree.setColumnWidth(1, 200)
        self.tree.setColumnWidth(2, 60)
        self.tree.setAlternatingRowColors(True)
        lay.addWidget(self.tree)

    def show_node(self, node, reader):
        self.tree.clear()
        if node.kind == "system":
            self.title.setText(node.label)
            self._show_system(node)
            return
        self.title.setText(
            f"#{node.index}  {typeids.type_name(node.type_id)}   "
            f"(0x{node.type_id:08X})   off=0x{reader.object_offset(reader.dict_entries[node.index]):X}   "
            f"size=0x{node.size:X}"
        )
        for f in node.fields:
            link = ""
            if f.link:
                link = f"  → {f.link[0]}:{f.link[1]}"
            it = QtWidgets.QTreeWidgetItem([f"+0x{f.offset:X}", f.name, f.kind, f.text + link])
            if f.link and f.link[0] in ("object", "atom"):
                it.setForeground(3, QtGui.QBrush(QtGui.QColor("#7fb2ff")))
            self.tree.addTopLevelItem(it)

    def _show_system(self, node):
        if node.id == "sys_typereg":
            for i, tid, name in node.extra:
                self.tree.addTopLevelItem(QtWidgets.QTreeWidgetItem([str(i), name, "type", f"0x{tid:08X}"]))
        elif node.id == "sys_subref":
            for idx, obj, off in node.extra:
                self.tree.addTopLevelItem(QtWidgets.QTreeWidgetItem([str(idx), f"-> obj#{obj}", "subref", f"+0x{off:X}"]))
        elif node.id == "sys_header":
            for k, v in node.extra.items():
                vs = f"0x{v:X}" if isinstance(v, int) else str(v)
                self.tree.addTopLevelItem(QtWidgets.QTreeWidgetItem(["", k, "", vs]))


class MainWindow(QtWidgets.QMainWindow):
    def __init__(self, path=None):
        super().__init__()
        self.setWindowTitle("PsgInspect")
        self.resize(1300, 820)
        self.reader = None
        self.node_items = {}

        self.scene = QtWidgets.QGraphicsScene()
        self.view = GraphView(self.scene)
        self.setCentralWidget(self.view)

        self.inspector = Inspector()
        dock = QtWidgets.QDockWidget("Inspector")
        dock.setWidget(self.inspector)
        dock.setMinimumWidth(430)
        self.addDockWidget(QtCore.Qt.RightDockWidgetArea, dock)

        tb = self.addToolBar("main")
        tb.addAction("Open…", self.open_dialog)
        self.chk_system = QtGui.QAction("System nodes", self, checkable=True, checked=True)
        self.chk_system.triggered.connect(self.reload)
        tb.addAction(self.chk_system)
        tb.addAction("Relayout", self.relayout)
        tb.addAction("Fit", lambda: self.view.fitInView(self.scene.itemsBoundingRect(), QtCore.Qt.KeepAspectRatio))

        self.scene.selectionChanged.connect(self._on_selection)
        self.statusBar().showMessage("Open a .psg or .rx2 file")

        if path:
            self.load(path)

    # ---- data ----
    def open_dialog(self):
        p, _ = QtWidgets.QFileDialog.getOpenFileName(
            self, "Open PSG / RX2", "", "PSG/RX2 (*.psg *.rx2);;All files (*)")
        if p:
            self.load(p)

    def load(self, path):
        try:
            self.reader = PsgReader.parse_file(path)
        except Exception as ex:
            QtWidgets.QMessageBox.critical(self, "Parse error", str(ex))
            return
        plat = "Xbox360 rx2" if self.reader.is_xbox360 else "PS3 psg"
        self.setWindowTitle(f"PsgInspect — {path}")
        self.statusBar().showMessage(
            f"{plat}   arena 0x{self.reader.arena_id:08X}   "
            f"{self.reader.num_used} objects   {len(self.reader.subreference_records)} subrefs")
        self.reload()

    def reload(self):
        if not self.reader:
            return
        self.scene.clear()
        self.node_items.clear()
        nodes, edges = build_graph(self.reader, include_system=self.chk_system.isChecked())
        for n in nodes:
            item = NodeItem(n)
            self.scene.addItem(item)
            self.node_items[n.id] = item
        for e in edges:
            s = self.node_items.get(e.src)
            d = self.node_items.get(e.dst)
            if s and d:
                self.scene.addItem(EdgeItem(s, d, e.label, e.kind))
        self._layout(nodes, edges)
        self.view.fitInView(self.scene.itemsBoundingRect().adjusted(-40, -40, 40, 40),
                            QtCore.Qt.KeepAspectRatio)

    def relayout(self):
        if self.reader:
            nodes, edges = build_graph(self.reader, include_system=self.chk_system.isChecked())
            self._layout(nodes, edges)

    def _layout(self, nodes, edges):
        """Layered left-to-right layout. Depth = BFS distance from a root set,
        which stays bounded and handles cycles (the mesh RenderModel<->OptiMesh
        cycle and TOC fan-out would blow up a longest-path scheme)."""
        obj_ids = [n.id for n in nodes if n.kind == "object"]
        idset = set(obj_ids)
        succ = {i: [] for i in obj_ids}
        indeg = {i: 0 for i in obj_ids}
        for e in edges:
            if e.kind in ("ref", "atom", "baseres") and e.src in idset and e.dst in idset:
                succ[e.src].append(e.dst)
                indeg[e.dst] += 1

        # Roots: nodes nothing points at (fall back to lowest indegree).
        roots = [i for i in obj_ids if indeg[i] == 0]
        if not roots:
            roots = sorted(obj_ids, key=lambda i: indeg[i])[:1]

        from collections import deque
        depth = {}
        dq = deque()
        for r in roots:
            depth[r] = 0
            dq.append(r)
        while dq:
            i = dq.popleft()
            for j in succ[i]:
                if j not in depth:
                    depth[j] = depth[i] + 1
                    dq.append(j)
        # any unreached (inside a pure cycle) → place after their deepest parent
        for i in obj_ids:
            depth.setdefault(i, 0)

        col_x = 300
        row_y = 70
        buckets = {}
        for i in obj_ids:
            buckets.setdefault(depth[i], []).append(i)
        for d in sorted(buckets):
            for k, i in enumerate(sorted(buckets[d], key=lambda x: self.node_items[x].node.index)):
                self.node_items[i].setPos(320 + d * col_x, 40 + k * row_y)
        # system nodes in a column on the far left
        sy = 40
        for n in nodes:
            if n.kind == "system":
                self.node_items[n.id].setPos(20, sy)
                sy += 90
        for item in self.node_items.values():
            for e in item.edges:
                e.update_path()

    def _on_selection(self):
        try:
            items = self.scene.selectedItems()
        except RuntimeError:
            return  # scene torn down during shutdown
        for it in items:
            if isinstance(it, NodeItem):
                self.inspector.show_node(it.node, self.reader)
                return


def run_gui(path=None):
    app = QtWidgets.QApplication.instance() or QtWidgets.QApplication(sys.argv)
    app.setStyle("Fusion")
    _apply_dark(app)
    w = MainWindow(path)
    w.show()
    return app.exec()


def _apply_dark(app):
    pal = QtGui.QPalette()
    pal.setColor(QtGui.QPalette.Window, QtGui.QColor("#1b1e24"))
    pal.setColor(QtGui.QPalette.WindowText, QtGui.QColor("#e6e6e6"))
    pal.setColor(QtGui.QPalette.Base, QtGui.QColor("#20242b"))
    pal.setColor(QtGui.QPalette.AlternateBase, QtGui.QColor("#262b33"))
    pal.setColor(QtGui.QPalette.Text, QtGui.QColor("#e6e6e6"))
    pal.setColor(QtGui.QPalette.Button, QtGui.QColor("#262b33"))
    pal.setColor(QtGui.QPalette.ButtonText, QtGui.QColor("#e6e6e6"))
    pal.setColor(QtGui.QPalette.Highlight, QtGui.QColor("#3d6ea5"))
    pal.setColor(QtGui.QPalette.HighlightedText, QtGui.QColor("#ffffff"))
    app.setPalette(pal)
