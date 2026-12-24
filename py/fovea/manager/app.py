"""The fovea manager's window: Firmware (patch the update, once), Looks (choose and make looks),
Install (write FOVEA.BIN to the card). The work is in core.py.

    uv run --extra manager fovea-manager
"""

import sys
from pathlib import Path

from PySide6.QtCore import Qt, QThread, Signal
from PySide6.QtGui import QImage, QPixmap
from PySide6.QtWidgets import (
    QAbstractItemView,
    QApplication,
    QCheckBox,
    QComboBox,
    QDialog,
    QDialogButtonBox,
    QFileDialog,
    QFormLayout,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QSizePolicy,
    QStackedWidget,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

from ..firmware import TARGETS
from ..looks import OFF, Look, LookError
from . import core

APP = "fovea manager"
GRAIN = ("Off", "Weak", "Medium", "Strong")
INPUTS = (("srgb", "Rec.709 / sRGB (most creative LUTs)"),
          ("cineon", "Cineon log (print film LUTs, such as Resolve's Film Looks)"))
STYLE = """
QLabel#title { font-size: 21px; font-weight: 600; }
QLabel#hint { color: palette(placeholder-text); }
QLabel#ok { color: #2e9d50; }
QLabel#bad { color: #d4423b; }
QFrame#caution { background: rgba(255, 149, 0, 0.12); border: 1px solid rgba(255, 149, 0, 0.45);
                 border-radius: 8px; }
QListWidget#nav { border: none; font-size: 14px; outline: 0; }
QListWidget#nav { background: transparent; }
QListWidget#nav::item { padding: 10px 14px; border-radius: 6px; color: palette(text); }
QListWidget#nav::item:selected { background: palette(highlight); color: palette(highlighted-text); }
QPushButton#primary { font-weight: 600; padding: 6px 16px; }
"""


def label(text: str, name: str = "", wrap: bool = True) -> QLabel:
    w = QLabel(text)
    w.setWordWrap(wrap)
    w.setTextFormat(Qt.TextFormat.RichText)
    w.setOpenExternalLinks(True)
    if name:
        w.setObjectName(name)
    if not wrap:    # its lines are fixed: never squeeze them
        w.setMinimumHeight(w.sizeHint().height())
    return w


def caution(text: str) -> QFrame:
    box = QFrame()
    box.setObjectName("caution")
    lay = QHBoxLayout(box)
    lay.setContentsMargins(12, 10, 12, 10)
    lay.addWidget(label(text))
    return box


def button(text: str, slot, primary: bool = False) -> QPushButton:
    b = QPushButton(text)
    b.clicked.connect(slot)
    if primary:
        b.setObjectName("primary")
        b.setDefault(True)
    return b


def row(*widgets, stretch: bool = True) -> QHBoxLayout:
    lay = QHBoxLayout()
    for w in widgets:
        if isinstance(w, int):
            lay.addSpacing(w)
        else:
            lay.addWidget(w)
    if stretch:
        lay.addStretch(1)
    return lay


def page(title: str, intro: str) -> tuple[QWidget, QVBoxLayout]:
    w = QWidget()
    lay = QVBoxLayout(w)
    lay.setContentsMargins(28, 24, 28, 24)
    lay.setSpacing(12)
    lay.addWidget(label(title, "title"))
    lay.addWidget(label(intro))
    return w, lay


def error_box(parent: QWidget, title: str, text: str) -> None:
    QMessageBox.warning(parent, title, text)


def pixmap(img, width: int = 236) -> QPixmap:
    import numpy as np

    a = (np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8)
    h, w = a.shape[:2]
    data = np.ascontiguousarray(a).tobytes()
    q = QImage(data, w, h, 3 * w, QImage.Format.Format_RGB888).copy()
    return QPixmap.fromImage(q).scaledToWidth(width, Qt.TransformationMode.SmoothTransformation)


class Worker(QThread):
    """Runs fn(*args) off the window's thread."""

    done = Signal(object)
    failed = Signal(str)

    def __init__(self, fn, *args):
        super().__init__()
        self.fn, self.args = fn, args

    def run(self):
        try:
            self.done.emit(self.fn(*self.args))
        except Exception as e:  # noqa: BLE001 - shown to the user
            self.failed.emit(str(e) or type(e).__name__)


class State:
    """What the pages share: the stock firmware, the catalog and remembered paths."""

    def __init__(self):
        self.settings = core.Settings()
        self.stock: core.Stock | None = None
        self.catalog: core.Catalog | None = None
        self.catalog_error = ""
        try:
            self.catalog = core.Catalog()
        except (core.ManagerError, LookError) as e:
            self.catalog_error = str(e)
        path = self.settings.value("stock")
        if path and Path(path).is_file():
            try:
                self.stock = core.load_stock(Path(path))
            except (OSError, core.ManagerError):
                pass

    def set_stock(self, path: Path) -> None:
        self.stock = core.load_stock(path)
        self.settings.setValue("stock", str(path))

    def choose_stock(self, parent: QWidget) -> bool:
        path, _ = QFileDialog.getOpenFileName(
            parent, "Stock firmware", str(Path.home()), "Olympus firmware (*.BIN *.bin *.lzma)")
        if not path:
            return False
        try:
            self.set_stock(Path(path))
        except (OSError, core.ManagerError) as e:
            error_box(parent, "Not the right firmware", str(e))
            return False
        return True


class CardPicker(QWidget):
    """The SD card to write to: mounted removable volumes, or any folder."""

    changed = Signal()

    def __init__(self, state: State):
        super().__init__()
        self.state = state
        self.combo = QComboBox()
        self.combo.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        self.combo.currentIndexChanged.connect(self._picked)
        lay = QHBoxLayout(self)
        lay.setContentsMargins(0, 0, 0, 0)
        lay.addWidget(self.combo, 1)
        lay.addWidget(button("Refresh", self.refresh))
        lay.addWidget(button("Folder...", self.folder))
        self.refresh()

    def refresh(self) -> None:
        last = self.state.settings.value("card")
        cards = core.find_cards()
        if last and Path(last).is_dir() and all(str(c.path) != last for c in cards):
            cards.append(core.card_at(Path(last)))
        self.combo.blockSignals(True)
        self.combo.clear()
        for c in cards:
            self.combo.addItem(c.label, str(c.path))
        if not cards:
            self.combo.addItem("No card found: insert one, or choose a folder", None)
        i = self.combo.findData(last)
        self.combo.setCurrentIndex(max(i, 0))
        self.combo.blockSignals(False)
        self.changed.emit()

    def folder(self) -> None:
        path = QFileDialog.getExistingDirectory(self, "SD card", str(Path.home()))
        if path:
            self.state.settings.setValue("card", path)
            self.refresh()

    def _picked(self) -> None:
        if self.combo.currentData():
            self.state.settings.setValue("card", self.combo.currentData())
        self.changed.emit()

    def path(self) -> Path | None:
        data = self.combo.currentData()
        return Path(data) if data else None


class FirmwarePage(QWidget):
    def __init__(self, state: State):
        super().__init__()
        self.state = state
        target = TARGETS[core.TARGET]
        w, lay = page(
            "Patch the firmware",
            f"Do this once. fovea adds a small loader to the {target.model}'s body firmware "
            f"{target.version[:3]}. After that, fovea itself is a file on the SD card, and "
            "removing that file gives you the stock camera back.")
        lay.addWidget(caution(
            "<b>Experimental.</b> This patches your camera's firmware, and a failed flash can "
            "brick the camera. Only use a camera you can afford to lose."))
        form = QFormLayout()
        form.setHorizontalSpacing(16)
        self.stock_label = label("", wrap=False)
        form.addRow("Stock firmware", row(self.stock_label, button("Choose...", self.choose)))
        form.addRow("", label(
            f"fovea does not include Olympus firmware. You need <b>{target.file}</b><br>"
            f"({target.model} body firmware {target.version[:3]}), which fovea checks by its hash.",
            "hint", wrap=False))
        self.cards = CardPicker(state)
        form.addRow("SD card", self.cards)
        form.addRow("", label("A plain SD or SDHC card formatted in the camera: no Eye-Fi or "
                              "other Wi-Fi card.", "hint", wrap=False))
        lay.addLayout(form)
        self.write_btn = button("Write the firmware update to the card", self.write, primary=True)
        lay.addLayout(row(self.write_btn))
        lay.addWidget(label(
            "<b>Then flash it</b><ol>"
            "<li>Charge the battery fully. Take off the lens and anything on the accessory port."
            "</li><li>Camera off, card in. Hold <b>OK</b> and switch the camera on; keep holding "
            "OK until the orange lamp on the front lights up. The screen stays black.</li>"
            "<li>Wait a few minutes until the lamp blinks rapidly. <b>Do not switch off or open "
            "the battery or card door while the lamp is lit.</b></li>"
            "<li>Switch off. Setup menu &gt; Firmware still shows 1.6: that is right.</li></ol>"
            "If the camera boots into live view instead, the update did not start: try again, "
            "holding OK firmly before switching on. Then go on to <b>Looks</b> and "
            "<b>Install</b>, which also removes the update from the card."))
        lay.addStretch(1)
        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.addWidget(w)
        self.update_state()

    def update_state(self) -> None:
        s = self.state.stock
        if s:
            t = TARGETS[core.TARGET]
            self.stock_label.setText(f"{s.path.name} &nbsp;<span style='color:#2e9d50'>&#10003; "
                                     f"{t.model} {t.version[:3]}</span>")
        else:
            self.stock_label.setText("<i>none chosen</i>")
        self.write_btn.setEnabled(bool(s))

    def choose(self) -> None:
        self.state.choose_stock(self)
        self.update_state()

    def write(self) -> None:
        root = self.cards.path()
        if not root:
            error_box(self, "No card", "Insert the camera's SD card, or choose a folder.")
            return
        others = core.other_updates(root)
        if others and QMessageBox.question(
                self, "Other firmware updates",
                "The card has other firmware updates (" + ", ".join(p.name for p in others)
                + "). The camera needs ours to be the only one. Delete them?") \
                != QMessageBox.StandardButton.Yes:
            return
        try:
            data = core.patched_firmware(self.state.stock)
            out = core.write_firmware(root, data, remove_others=True)
        except Exception as e:  # noqa: BLE001
            error_box(self, "Could not write the update", str(e))
            return
        QMessageBox.information(
            self, "Firmware update written",
            f"Wrote {out.relative_to(root)} ({len(data) // 1024} KiB).\n\nEject the card, put it "
            "into the camera and flash it as described below.")


class LooksPage(QWidget):
    changed = Signal()

    def __init__(self, state: State):
        super().__init__()
        self.state = state
        w, lay = page(
            "Choose your looks",
            "The ticked looks go into your fovea, in this order: drag them to change it. Off is "
            "always first. Add looks of your own from a LUT (.cube) or a Lightroom preset.")
        self.counter = label("", wrap=False)
        lay.addWidget(self.counter)
        self.tree = QTreeWidget()
        self.tree.setHeaderLabels(["Look", "Tag", "Kind"])
        self.tree.setRootIsDecorated(False)
        self.tree.setDragDropMode(QAbstractItemView.DragDropMode.InternalMove)
        self.tree.setSelectionMode(QAbstractItemView.SelectionMode.SingleSelection)
        self.tree.setColumnWidth(0, 260)
        self.tree.setColumnWidth(1, 70)
        self.tree.itemChanged.connect(self._edited)
        self.tree.model().rowsMoved.connect(self._edited)
        lay.addWidget(self.tree, 1)
        self.remove_btn = button("Remove", self.remove)
        self.remove_btn.setEnabled(False)
        lay.addLayout(row(button("Add from LUT...", self.add_lut),
                          button("Add from Lightroom...", self.add_lightroom), self.remove_btn,
                          button("Defaults", self.defaults)))
        self.tree.currentItemChanged.connect(self._selected)
        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.addWidget(w)
        self.fill()

    def fill(self, selection: list[str] | None = None) -> None:
        cat = self.state.catalog
        if not cat:
            self.counter.setText(self.state.catalog_error)
            return
        looks = {lk.id: lk for lk in cat.looks()}
        if selection is None:
            selection = cat.load_selection() or [lk.id for lk in cat.built_in]
        order = [i for i in selection if i in looks] + [i for i in looks if i not in selection]
        self.tree.blockSignals(True)
        self.tree.clear()
        for ident in order:
            lk = looks[ident]
            kind = lk.source if cat.is_user(ident) else (
                "built in, fitted" if lk.fitted else "built in")
            item = QTreeWidgetItem([lk.label, lk.tag, kind])
            item.setData(0, Qt.ItemDataRole.UserRole, ident)
            flags = item.flags() | Qt.ItemFlag.ItemIsUserCheckable | Qt.ItemFlag.ItemIsDragEnabled
            flags &= ~Qt.ItemFlag.ItemIsDropEnabled
            if ident == OFF.id:
                flags &= ~(Qt.ItemFlag.ItemIsUserCheckable | Qt.ItemFlag.ItemIsDragEnabled)
            item.setFlags(flags)
            item.setCheckState(0, Qt.CheckState.Checked if ident in selection or ident == OFF.id
                               else Qt.CheckState.Unchecked)
            self.tree.addTopLevelItem(item)
        self.tree.blockSignals(False)
        self._edited()

    def _items(self):
        return [self.tree.topLevelItem(i) for i in range(self.tree.topLevelItemCount())]

    def chosen(self) -> list[Look]:
        looks = {lk.id: lk for lk in self.state.catalog.looks()} if self.state.catalog else {}
        ids = [it.data(0, Qt.ItemDataRole.UserRole) for it in self._items()
               if it.checkState(0) == Qt.CheckState.Checked]
        return [OFF] + [looks[i] for i in ids if i != OFF.id and i in looks]

    def problem(self) -> str:
        cat = self.state.catalog
        if not cat:
            return self.state.catalog_error
        chosen = self.chosen()
        fitted = sum(lk.fitted for lk in chosen)
        if len(chosen) > cat.bank.cap:
            return f"Too many looks: fovea has room for {cat.bank.cap}."
        if fitted > cat.bank.map_cap:
            return (f"Too many fitted looks (from Lightroom or a LUT): fovea has room for "
                    f"{cat.bank.map_cap}.")
        return ""

    def _edited(self, *_) -> None:
        items = self._items()
        if items and items[0].data(0, Qt.ItemDataRole.UserRole) != OFF.id:
            off = next(i for i, it in enumerate(items)
                       if it.data(0, Qt.ItemDataRole.UserRole) == OFF.id)
            self.tree.blockSignals(True)
            self.tree.insertTopLevelItem(0, self.tree.takeTopLevelItem(off))
            self.tree.blockSignals(False)
        cat = self.state.catalog
        if not cat:
            return
        chosen = self.chosen()
        fitted = sum(lk.fitted for lk in chosen)
        text = (f"{len(chosen)} of {cat.bank.cap} looks &nbsp;·&nbsp; {fitted} of "
                f"{cat.bank.map_cap} fitted (from Lightroom or a LUT)")
        bad = self.problem()
        self.counter.setText(f"<span style='color:#d4423b'>{bad}</span> &nbsp;{text}" if bad
                             else text)
        cat.save_selection([lk.id for lk in chosen])
        self.changed.emit()

    def _selected(self, item, _prev=None) -> None:
        ident = item.data(0, Qt.ItemDataRole.UserRole) if item else None
        self.remove_btn.setEnabled(bool(ident and self.state.catalog
                                        and self.state.catalog.is_user(ident)))

    def remove(self) -> None:
        item = self.tree.currentItem()
        ident = item.data(0, Qt.ItemDataRole.UserRole) if item else None
        if not ident or QMessageBox.question(
                self, "Remove look", f"Remove {item.text(0)} from your looks?") \
                != QMessageBox.StandardButton.Yes:
            return
        self.state.catalog.remove(ident)
        self.fill([lk.id for lk in self.chosen()])

    def defaults(self) -> None:
        self.fill([lk.id for lk in self.state.catalog.built_in])

    def _add(self, dialog: "ConvertDialog") -> None:
        if not self.state.catalog:
            error_box(self, APP, self.state.catalog_error)
            return
        if not self.state.stock and not self._need_stock():
            return
        if dialog.exec() and dialog.result_look:
            try:
                self.state.catalog.add(dialog.result_look, dialog.result_fit)
            except (core.ManagerError, LookError) as e:
                error_box(self, "Could not add the look", str(e))
                return
            self.fill([lk.id for lk in self.chosen()] + [dialog.result_look.id])

    def _need_stock(self) -> bool:
        QMessageBox.information(
            self, "Stock firmware needed",
            "The converter needs the camera's tone curves, which it reads from the stock "
            "firmware. Choose the stock firmware file.")
        return self.state.choose_stock(self)

    def add_lut(self) -> None:
        self._add(LutDialog(self.state, self))

    def add_lightroom(self) -> None:
        self._add(LightroomDialog(self.state, self))


class InstallPage(QWidget):
    def __init__(self, state: State, looks: LooksPage):
        super().__init__()
        self.state, self.looks = state, looks
        w, lay = page(
            "Install fovea",
            "Copies fovea with your looks to the root of the SD card. To update it later, write "
            "it again: nothing needs to be flashed. The firmware must be patched first.")
        self.summary = label("")
        lay.addWidget(self.summary)
        self.cards = CardPicker(state)
        self.cards.changed.connect(self.update_state)
        form = QFormLayout()
        form.addRow("SD card", self.cards)
        lay.addLayout(form)
        self.remove_update = QCheckBox(
            "Remove the firmware update (DCOLYMP) from the card: otherwise every power-on with OK "
            "held flashes it again")
        self.remove_update.setChecked(True)
        lay.addWidget(self.remove_update)
        self.write_btn = button("Write fovea to the card", self.write, primary=True)
        self.save_btn = button("Save FOVEA.BIN as...", self.save)
        lay.addLayout(row(self.write_btn, self.save_btn))
        lay.addWidget(caution(
            "Never run a USB firmware update from a computer while FOVEA.BIN is on the card."))
        lay.addWidget(label(
            "<b>Using it:</b> MENU &gt; Custom menu, tab <b>J</b>, last row <b>Fovea</b>. The "
            "film look, its strength and the other options are there.<br><b>If something goes "
            "wrong:</b> switch off (take the battery out if the camera hangs), delete FOVEA.BIN "
            "from the card on a computer, and the camera boots like stock again."))
        lay.addStretch(1)
        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.addWidget(w)
        looks.changed.connect(self.update_state)
        self.update_state()

    def update_state(self) -> None:
        bad = self.looks.problem()
        n = len(self.looks.chosen())
        self.summary.setText(f"<span style='color:#d4423b'>{bad}</span>" if bad else
                             f"fovea with {n} looks ({n - 1} besides Off).")
        root = self.cards.path()
        self.remove_update.setVisible(bool(root and core.pending_update(root)))
        self.write_btn.setEnabled(not bad and bool(root))
        self.save_btn.setEnabled(not bad)

    def image(self) -> bytes | None:
        try:
            return self.state.catalog.build(self.looks.chosen())
        except (LookError, core.ManagerError) as e:
            error_box(self, "Could not build fovea", str(e))
            return None

    def write(self) -> None:
        root = self.cards.path()
        data = self.image()
        if not root or data is None:
            return
        try:
            if self.remove_update.isVisible() and self.remove_update.isChecked():
                core.remove_updates(root)
            out = core.write_plugin(root, data)
        except OSError as e:
            error_box(self, "Could not write to the card", str(e))
            return
        self.update_state()
        QMessageBox.information(self, "fovea written",
                                f"Wrote {out.name} to {root}.\n\nEject the card and switch the "
                                "camera on.")

    def save(self) -> None:
        data = self.image()
        if data is None:
            return
        path, _ = QFileDialog.getSaveFileName(self, "Save FOVEA.BIN",
                                              str(Path.home() / core.PLUGIN_NAME))
        if path:
            Path(path).write_bytes(data)


class ConvertDialog(QDialog):
    """Shared by the LUT and Lightroom converters: names, grain, Convert, preview, Add."""

    def __init__(self, state: State, parent: QWidget, title: str, intro: str):
        super().__init__(parent)
        self.state = state
        self.result_look: Look | None = None
        self.result_fit: dict | None = None
        self.worker: Worker | None = None
        self.setWindowTitle(title)
        self.setMinimumWidth(760)
        self.lay = QVBoxLayout(self)
        self.lay.addWidget(label(intro))
        self.form = QFormLayout()
        self.form.setHorizontalSpacing(16)
        self.lay.addLayout(self.form)
        self.name = QLineEdit()
        self.name.setMaxLength(14)
        self.name.setPlaceholderText("its name in the menu, up to 14 characters")
        self.tag = QLineEdit()
        self.tag.setMaxLength(4)
        self.tag.setFixedWidth(70)
        self.grain = QComboBox()
        self.grain.addItems(GRAIN)

    def finish_form(self) -> None:
        self.form.addRow("Name", self.name)
        self.form.addRow("Tag", row(self.tag, label("shown on screen, up to 4 characters",
                                                    "hint", wrap=False)))
        self.form.addRow("Film grain", row(self.grain))
        self.convert_btn = button("Convert", self.convert, primary=True)
        self.status = label("", wrap=False)
        self.lay.addLayout(row(self.convert_btn, 8, self.status))
        self.preview = QHBoxLayout()
        self.lay.addLayout(self.preview)
        self.verdict = label("")
        self.lay.addWidget(self.verdict)
        buttons = QDialogButtonBox()
        self.add_btn = buttons.addButton("Add look", QDialogButtonBox.ButtonRole.AcceptRole)
        buttons.addButton(QDialogButtonBox.StandardButton.Cancel)
        self.add_btn.setEnabled(False)
        buttons.accepted.connect(self.accept)
        buttons.rejected.connect(self.reject)
        self.lay.addWidget(buttons)

    def suggest(self, stem: str) -> None:
        words = [w for w in stem.replace("_", " ").replace("-", " ").split() if w]
        name = " ".join(words)[:14].strip()
        if not self.name.text():
            self.name.setText(name)
        if not self.tag.text():
            self.tag.setText(("".join(w[0] for w in words) + (words[-1][1:] if words else ""))
                             [:4].upper())

    def job(self):
        """(fn, args) of the conversion, or raise ValueError with what is missing."""
        raise NotImplementedError

    def convert(self) -> None:
        name, tag = self.name.text().strip(), self.tag.text().strip()
        if not self.state.stock and not self.state.choose_stock(self):
            return
        try:
            if not name:
                raise ValueError("Give the look a name.")
            if not all(32 <= ord(c) < 127 for c in name + tag):
                raise ValueError("The camera shows only plain ASCII letters in names and tags.")
            fn, args = self.job()
        except ValueError as e:
            self.status.setText(f"<span style='color:#d4423b'>{e}</span>")
            return
        ident = self.state.catalog.unique_id(name)
        self.convert_btn.setEnabled(False)
        self.add_btn.setEnabled(False)
        self.status.setText("Converting... this takes a few seconds.")
        self.worker = Worker(fn, self.state.stock, *args, ident, name, tag,
                             self.grain.currentIndex())
        self.worker.done.connect(self.converted)
        self.worker.failed.connect(self.failed)
        self.worker.start()

    def failed(self, message: str) -> None:
        self.convert_btn.setEnabled(True)
        self.status.setText(f"<span style='color:#d4423b'>{message}</span>")

    def converted(self, r: core.Conversion) -> None:
        self.convert_btn.setEnabled(True)
        self.status.setText("")
        while self.preview.count():
            item = self.preview.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        for img, caption in zip(r.panels, r.captions):
            box = QVBoxLayout()
            pic = QLabel()
            pic.setPixmap(pixmap(img))
            box.addWidget(pic)
            box.addWidget(label(caption, "hint", wrap=False), 0, Qt.AlignmentFlag.AlignHCenter)
            holder = QWidget()
            holder.setLayout(box)
            self.preview.addWidget(holder)
        self.preview.addStretch(1)
        note = {"close": "a close match", "fair": "a fair match: small differences remain",
                "rough": "a rough match: the source does things a fovea look cannot follow "
                         "(colours of the same brightness turned different ways)"}[r.verdict]
        self.verdict.setText(
            f"<b>{note.capitalize()}.</b> Difference to the source: {r.error:.1f} "
            f"(the camera's own picture: {r.untouched:.1f}; Oklab x100, below 1.5 is hard to "
            "see). Live view shows the look's colours only; its tone curve is on the photos.")
        self.result_look, self.result_fit = r.look, r.fit
        self.add_btn.setEnabled(True)
        self.adjustSize()


class LutDialog(ConvertDialog):
    def __init__(self, state: State, parent: QWidget):
        super().__init__(state, parent, "Add a look from a LUT",
                         "fovea fits a look to the LUT: a colour matrix and tone curves the "
                         "camera applies to every photo.")
        self.cube: Path | None = None
        self.photos: list[Path] = []
        self.cube_label = label("<i>none chosen</i>", wrap=False)
        self.form.addRow("LUT", row(self.cube_label, button("Choose...", self.choose_cube)))
        self.input = QComboBox()
        for key, text in INPUTS:
            self.input.addItem(text, key)
        self.form.addRow("LUT input", self.input)
        self.photos_label = label("<i>none</i>", wrap=False)
        self.form.addRow("Camera photos", row(self.photos_label,
                                              button("Choose...", self.choose_photos),
                                              button("Clear", self.clear_photos)))
        self.form.addRow("", label(
            "Optional: E-PL3 JPEGs shot in picture mode Natural, all settings 0.<br>With them "
            "the look follows your kind of scenes more closely; the first is the preview.",
            "hint", wrap=False))
        self.finish_form()

    def choose_cube(self) -> None:
        path, _ = QFileDialog.getOpenFileName(self, "LUT", str(Path.home()), "LUT (*.cube)")
        if path:
            self.cube = Path(path)
            self.cube_label.setText(self.cube.name)
            self.input.setCurrentIndex(self.input.findData(core.guess_input(self.cube)))
            self.suggest(self.cube.stem)

    def choose_photos(self) -> None:
        paths, _ = QFileDialog.getOpenFileNames(self, "Camera photos", str(Path.home()),
                                                "Photos (*.jpg *.jpeg *.JPG *.tif *.tiff)")
        if paths:
            self.photos = [Path(p) for p in paths]
            self.photos_label.setText(f"{len(self.photos)} photos")

    def clear_photos(self) -> None:
        self.photos = []
        self.photos_label.setText("<i>none</i>")

    def job(self):
        if not self.cube:
            raise ValueError("Choose a LUT.")
        return core.convert_lut, (self.cube, self.input.currentData(), self.photos)


class LightroomDialog(ConvertDialog):
    def __init__(self, state: State, parent: QWidget):
        super().__init__(
            state, parent, "Add a look from a Lightroom preset",
            "fovea fits a look to what the preset does to your photos. Take a few varied photos "
            "with the E-PL3 (JPEG, picture mode Natural, all settings 0), apply the preset to "
            "them in Lightroom Classic with its vignette off, and export them at full size as "
            "JPEG or TIFF (sRGB) under the same names.")
        self.camera: list[Path] = []
        self.exported: list[Path] = []
        self.camera_label = label("<i>none chosen</i>", wrap=False)
        self.export_label = label("<i>none chosen</i>", wrap=False)
        self.form.addRow("Camera photos", row(self.camera_label,
                                              button("Choose...", self.choose_camera)))
        self.form.addRow("Lightroom exports", row(self.export_label,
                                                  button("Choose...", self.choose_exported)))
        self.match_label = label("", "hint", wrap=False)
        self.form.addRow("", self.match_label)
        self.finish_form()

    def _pick(self, title: str) -> list[Path]:
        paths, _ = QFileDialog.getOpenFileNames(self, title, str(Path.home()),
                                                "Photos (*.jpg *.jpeg *.JPG *.tif *.tiff)")
        return [Path(p) for p in paths]

    def choose_camera(self) -> None:
        self.camera = self._pick("Camera photos") or self.camera
        self.camera_label.setText(f"{len(self.camera)} photos" if self.camera else "")
        self._match()

    def choose_exported(self) -> None:
        self.exported = self._pick("Lightroom exports") or self.exported
        self.export_label.setText(f"{len(self.exported)} photos" if self.exported else "")
        if self.exported:
            self.suggest(self.exported[0].parent.name)
        self._match()

    def _match(self) -> None:
        pairs, missing = core.match_pairs(self.camera, self.exported)
        text = f"{len(pairs)} pairs"
        if missing:
            text += " · no export for " + ", ".join(p.name for p in missing[:4]) + (
                "..." if len(missing) > 4 else "")
        self.match_label.setText(text if self.camera and self.exported else "")

    def job(self):
        pairs, _ = core.match_pairs(self.camera, self.exported)
        if not pairs:
            raise ValueError("Choose the camera photos and their Lightroom exports.")
        return core.convert_lightroom, (pairs,)


class Window(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle(APP)
        self.resize(980, 700)
        self.state = State()
        nav = QListWidget()
        nav.setObjectName("nav")
        nav.setFixedWidth(190)
        pages = QStackedWidget()
        self.firmware = FirmwarePage(self.state)
        self.looks = LooksPage(self.state)
        self.install = InstallPage(self.state, self.looks)
        for title, w in (("1   Firmware", self.firmware), ("2   Looks", self.looks),
                         ("3   Install", self.install)):
            QListWidgetItem(title, nav)
            pages.addWidget(w)
        nav.currentRowChanged.connect(pages.setCurrentIndex)
        nav.currentRowChanged.connect(lambda _: self._refresh())
        nav.setCurrentRow(0 if not self.state.stock else 1)
        body = QWidget()
        lay = QHBoxLayout(body)
        lay.setContentsMargins(10, 10, 0, 10)
        side = QVBoxLayout()
        side.addWidget(label("<b style='font-size:17px'>fovea</b>", wrap=False))
        side.addSpacing(8)
        side.addWidget(nav, 1)
        side.addWidget(label("Olympus E-PL3", "hint"))
        lay.addLayout(side)
        line = QFrame()
        line.setFrameShape(QFrame.Shape.VLine)
        line.setFrameShadow(QFrame.Shadow.Sunken)
        lay.addWidget(line)
        lay.addWidget(pages, 1)
        self.setCentralWidget(body)

    def _refresh(self) -> None:
        self.firmware.update_state()
        self.install.update_state()


def self_test() -> int:
    """Checks a bundle: the plugin image and its bank, the SDK files, the converters' imports."""
    import tempfile

    import numpy as np

    from ..patching import PATCHES

    cat = core.Catalog()
    lut_fit = core._tool("lut_fit")
    lr = lut_fit.lr
    assert f"{core.TARGET}/fovea-loader" in PATCHES
    # a fit on made-up camera curves (no stock firmware here): a LUT that warms
    i = np.arange(256) / 255
    blob = bytearray(lr.Y_CURVE - lr.FW_BASE + 512)
    for addr, curve in ((lr.RGB_CURVE, i ** (1 / 2.2)), (lr.Y_CURVE, i)):
        blob[addr - lr.FW_BASE:addr - lr.FW_BASE + 512] = np.round(curve * 1023).astype(
            "<u2").tobytes()
    g = np.linspace(0, 1, 9)
    rows = [f"{min(1, r * 1.05):.5f} {gg:.5f} {b * 0.92:.5f}" for b in g for gg in g for r in g]
    with tempfile.TemporaryDirectory() as tmp:
        cube = Path(tmp) / "warm.cube"
        cube.write_text("LUT_3D_SIZE 9\n" + "\n".join(rows) + "\n")
        _, _, _, stats = lut_fit.fit_lut(lr.Camera(bytes(blob)), lut_fit.Cube(cube))
    assert stats["grid"]["mean"] < stats["grid"]["untouched_mean"]
    print(f"fovea manager: {len(cat.built_in)} looks of {cat.bank.cap}, a LUT fit "
          f"{stats['grid']['mean']:.2f} (untouched {stats['grid']['untouched_mean']:.2f}), "
          f"patches {', '.join(PATCHES)}")
    return 0


def main() -> None:
    if "--self-test" in sys.argv:
        sys.exit(self_test())
    app = QApplication(sys.argv)
    app.setApplicationName(APP)
    app.setStyleSheet(STYLE)
    win = Window()
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
