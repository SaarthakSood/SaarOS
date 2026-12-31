import os
import shutil
import subprocess
import sys
from pathlib import Path
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk
from datetime import datetime

from database import database_dir, database_ready, download_and_install_database
from quarantine import delete_file, list_entries, quarantine_file, restore_file
from scanner import find_clamav_engine, parse_detection, scan_directory

APP_NAME = "HexoShield"
VERSION = "0.4 Desktop"

# Quarantine is always a deliberate, user-confirmed action. Detections are never moved automatically.


class HexoShieldApp:
    C = {
        "bg": "#101419",
        "sidebar": "#151b22",
        "surface": "#1a222b",
        "surface2": "#202a35",
        "surface3": "#26323e",
        "border": "#2c3946",
        "text": "#edf2f6",
        "muted": "#9aa8b6",
        "dim": "#71808e",
        "amber": "#d9a441",
        "amber_hi": "#edbd5e",
        "green": "#55c58a",
        "green_bg": "#18372c",
        "red": "#ef7777",
        "red_bg": "#3a2225",
        "blue": "#79aee8",
    }

    def __init__(self, root):
        self.root = root
        self.root.title(f"{APP_NAME}  |  {VERSION}")
        self.root.geometry("1120x760")
        self.root.minsize(820, 620)
        self.root.configure(bg=self.C["bg"])
        self.engine = self._find_engine()
        self.process = None
        self.detections = []
        self.quarantine_frame = None
        self.quarantine_tree = None
        self.scanning = False
        self.updating = False
        self.scan_started = None
        self.last_result = "Not run yet"
        self.threat_count = "—"
        self.path_var = tk.StringVar(value=os.path.expanduser("~"))
        self.status_var = tk.StringVar(value="Ready when you are.")
        self.engine_var = tk.StringVar(value="Checking local scanner…")
        self.active_nav = "Overview"
        self._configure_ttk()
        self._build()
        self._refresh_engine()

    def _configure_ttk(self):
        style = ttk.Style()
        try:
            style.theme_use("clam")
        except tk.TclError:
            pass
        style.configure("Hexo.Vertical.TScrollbar",
                        background=self.C["surface2"], troughcolor=self.C["surface"],
                        bordercolor=self.C["surface"], arrowcolor=self.C["muted"])

    def _label(self, parent, text, size=10, color=None, weight="normal", **kw):
        return tk.Label(parent, text=text, bg=kw.pop("bg", self.C["surface"]),
                        fg=color or self.C["text"],
                        font=("Segoe UI", size, weight), **kw)

    def _panel(self, parent, bg=None, padx=18, pady=16):
        return tk.Frame(parent, bg=bg or self.C["surface"],
                        highlightbackground=self.C["border"], highlightthickness=1,
                        padx=padx, pady=pady)

    def _button(self, parent, text, command, primary=False, **kw):
        bg = self.C["amber"] if primary else self.C["surface2"]
        fg = "#171a1d" if primary else self.C["text"]
        active = self.C["amber_hi"] if primary else self.C["surface3"]
        return tk.Button(parent, text=text, command=command, bg=bg, fg=fg,
                         activebackground=active, activeforeground=fg,
                         relief="flat", bd=0, cursor="hand2",
                         font=("Segoe UI", 10, "bold" if primary else "normal"),
                         padx=16, pady=10, **kw)

    def _build(self):
        shell = tk.Frame(self.root, bg=self.C["bg"])
        shell.pack(fill="both", expand=True)

        self.sidebar = tk.Frame(shell, bg=self.C["sidebar"], width=225)
        self.sidebar.pack(side="left", fill="y")
        self.sidebar.pack_propagate(False)

        brand = tk.Frame(self.sidebar, bg=self.C["sidebar"], padx=20, pady=24)
        brand.pack(fill="x")
        mark = tk.Canvas(brand, width=34, height=38, bg=self.C["sidebar"],
                         highlightthickness=0)
        mark.pack(side="left", padx=(0, 10))
        mark.create_polygon(17, 2, 31, 8, 29, 25, 17, 35, 5, 25, 3, 8,
                            fill="", outline=self.C["amber"], width=2)
        mark.create_line(10, 18, 15, 23, 24, 13, fill=self.C["green"], width=2)
        names = tk.Frame(brand, bg=self.C["sidebar"])
        names.pack(side="left")
        self._label(names, "HexoShield", 16, self.C["text"], "bold",
                    bg=self.C["sidebar"]).pack(anchor="w")
        self._label(names, "PROTECTION IN EVERY LAYER", 7, self.C["muted"], "bold",
                    bg=self.C["sidebar"]).pack(anchor="w", pady=(2, 0))

        self._label(self.sidebar, "WORKSPACE", 8, self.C["dim"], "bold",
                    bg=self.C["sidebar"]).pack(anchor="w", padx=21, pady=(22, 10))
        self.nav_buttons = {}
        for name, glyph in [("Overview", "⌂"), ("Scan center", "◎"),
                            ("Quarantine", "▤"), ("Scan history", "◷"),
                            ("Settings", "⚙")]:
            b = tk.Button(self.sidebar, text=f"  {glyph}     {name}",
                          command=lambda n=name: self._navigate(n),
                          anchor="w", bg=self.C["sidebar"], fg=self.C["muted"],
                          activebackground=self.C["surface2"],
                          activeforeground=self.C["text"], relief="flat", bd=0,
                          padx=16, pady=12, font=("Segoe UI", 10), cursor="hand2")
            b.pack(fill="x", padx=10, pady=2)
            self.nav_buttons[name] = b
        self._set_nav("Overview")

        bottom = tk.Frame(self.sidebar, bg=self.C["sidebar"], padx=17, pady=18)
        bottom.pack(side="bottom", fill="x")
        tk.Frame(bottom, bg=self.C["border"], height=1).pack(fill="x", pady=(0, 13))
        self._label(bottom, "LOCAL SCANNER", 8, self.C["dim"], "bold",
                    bg=self.C["sidebar"]).pack(anchor="w")
        self._label(bottom, "ClamAV integration", 9, self.C["muted"],
                    bg=self.C["sidebar"]).pack(anchor="w", pady=(5, 0))
        self._label(bottom, VERSION, 8, self.C["dim"],
                    bg=self.C["sidebar"]).pack(anchor="w", pady=(14, 0))

        self.main = tk.Frame(shell, bg=self.C["bg"], padx=30, pady=25)
        self.main.pack(side="left", fill="both", expand=True)
        self._build_header()
        self._build_dashboard()

    def _build_header(self):
        top = tk.Frame(self.main, bg=self.C["bg"])
        top.pack(fill="x", pady=(0, 22))
        left = tk.Frame(top, bg=self.C["bg"])
        left.pack(side="left")
        self.page_title = self._label(left, "Overview", 23, self.C["text"], "bold",
                                      bg=self.C["bg"])
        self.page_title.pack(anchor="w")
        self.page_subtitle = self._label(left, "Your local security snapshot.", 10,
                                          self.C["muted"], bg=self.C["bg"])
        self.page_subtitle.pack(anchor="w", pady=(4, 0))
        right = tk.Frame(top, bg=self.C["bg"])
        right.pack(side="right", anchor="ne")
        self.update_btn = self._button(right, "↓  Update signatures", self._start_update, True)
        self.update_btn.pack(anchor="e", pady=(0, 8))
        self.engine_pill = tk.Label(right, textvariable=self.engine_var,
                                    bg=self.C["surface"], fg=self.C["muted"],
                                    padx=12, pady=8, font=("Segoe UI", 8, "bold"))
        self.engine_pill.pack(anchor="e")
        self._label(right, "ENGINE: LOCAL", 8, self.C["dim"], "bold",
                    bg=self.C["bg"]).pack(anchor="e", pady=(5, 0))

    def _build_dashboard(self):
        self.dashboard = tk.Frame(self.main, bg=self.C["bg"])
        self.dashboard.pack(fill="both", expand=True)
        hero = self._panel(self.dashboard, padx=22, pady=20)
        hero.pack(fill="x")
        row = tk.Frame(hero, bg=self.C["surface"])
        row.pack(fill="x")
        info = tk.Frame(row, bg=self.C["surface"])
        info.pack(side="left", fill="x", expand=True)
        self._label(info, "MANUAL SCAN", 8, self.C["amber"], "bold").pack(anchor="w")
        self._label(info, "Ready to scan", 20, self.C["text"], "bold").pack(anchor="w", pady=(7, 3))
        self._label(info, "Choose a folder and let the local scanner inspect its files.",
                    10, self.C["muted"]).pack(anchor="w")
        self._button(row, "Choose folder to scan  →", self._browse, True).pack(
            side="right", padx=(15, 0), pady=8)

        pathrow = tk.Frame(hero, bg=self.C["surface"])
        pathrow.pack(fill="x", pady=(18, 0))
        self.path_entry = tk.Entry(pathrow, textvariable=self.path_var,
                                   bg=self.C["bg"], fg=self.C["text"],
                                   insertbackground=self.C["text"], relief="flat",
                                   highlightthickness=1, highlightbackground=self.C["border"],
                                   highlightcolor=self.C["amber"], font=("Segoe UI", 10))
        self.path_entry.pack(side="left", fill="x", expand=True, ipady=11, padx=(0, 9))
        self._button(pathrow, "Browse", self._browse).pack(side="left")
        self.scan_btn = self._button(pathrow, "▶  Start scan", self._start_scan, True)
        self.scan_btn.pack(side="left", padx=(9, 0))
        self.stop_btn = self._button(pathrow, "Stop", self._stop_scan)
        self.stop_btn.configure(state="disabled")
        self.stop_btn.pack(side="left", padx=(8, 0))

        cards = tk.Frame(self.dashboard, bg=self.C["bg"])
        cards.pack(fill="x", pady=16)
        self.last_card = self._metric(cards, "LAST SCAN", self.last_result,
                                      "A scan has not been run", "◷")
        self.last_card.pack(side="left", fill="both", expand=True, padx=(0, 9))
        self.threat_card = self._metric(cards, "THREATS DETECTED", self.threat_count,
                                        "No scan data yet", "◇")
        self.threat_card.pack(side="left", fill="both", expand=True, padx=5)
        self.db_card = self._metric(cards, "SIGNATURE DATABASE", "Not installed",
                                    "Click Update signatures to download", "▦")
        self.db_card.pack(side="left", fill="both", expand=True, padx=(9, 0))

        lower = tk.Frame(self.dashboard, bg=self.C["bg"])
        lower.pack(fill="both", expand=True)
        activity = self._panel(lower, padx=18, pady=16)
        activity.pack(side="left", fill="both", expand=True, padx=(0, 9))
        head = tk.Frame(activity, bg=self.C["surface"])
        head.pack(fill="x")
        self._label(head, "Recent activity", 13, self.C["text"], "bold").pack(side="left")
        self._label(head, "LOCAL LOG", 8, self.C["dim"], "bold").pack(side="right")
        self._label(activity, "Scan events and scanner output appear here.",
                    9, self.C["muted"]).pack(anchor="w", pady=(4, 9))
        logwrap = tk.Frame(activity, bg=self.C["bg"])
        logwrap.pack(fill="both", expand=True)
        self.output = tk.Text(logwrap, bg=self.C["bg"], fg="#cbd5df",
                              insertbackground=self.C["text"], relief="flat",
                              wrap="word", font=("Consolas", 9), padx=12, pady=10,
                              state="disabled", selectbackground=self.C["surface3"])
        scroll = ttk.Scrollbar(logwrap, command=self.output.yview,
                               style="Hexo.Vertical.TScrollbar")
        self.output.configure(yscrollcommand=scroll.set)
        self.output.pack(side="left", fill="both", expand=True)
        scroll.pack(side="right", fill="y")

        layers = self._panel(lower, padx=17, pady=16)
        layers.configure(width=245)
        layers.pack(side="left", fill="y")
        layers.pack_propagate(False)
        self._label(layers, "Protection layers", 13, self.C["text"], "bold").pack(anchor="w")
        self._label(layers, "What this prototype includes", 9, self.C["muted"]).pack(
            anchor="w", pady=(4, 13))
        self._layer(layers, "On-demand scanning", "Available", self.C["green"])
        self._layer(layers, "Real-time monitoring", "Not included", self.C["dim"])
        self._layer(layers, "Manual quarantine", "Available", self.C["green"])
        self._layer(layers, "Signature updates", "GitHub release", self.C["amber"])

        footer = tk.Frame(self.dashboard, bg=self.C["bg"])
        footer.pack(fill="x", pady=(15, 0))
        tk.Frame(footer, bg=self.C["border"], height=1).pack(fill="x", pady=(0, 9))
        self._label(footer,
            "MANUAL SCANNING   •   No real-time protection or automatic remediation",
            8, self.C["dim"], "bold", bg=self.C["bg"]).pack(anchor="w")
        self._log("HexoShield is ready. Select a folder to begin a manual scan.")
        self._log("Scans use the local ClamAV engine and the verified GitHub signature database.")

    def _metric(self, parent, title, value, detail, glyph):
        card = self._panel(parent, padx=16, pady=14)
        top = tk.Frame(card, bg=self.C["surface"])
        top.pack(fill="x")
        self._label(top, title, 8, self.C["muted"], "bold").pack(side="left")
        self._label(top, glyph, 13, self.C["amber"], "bold").pack(side="right")
        value_label = self._label(card, value, 18, self.C["text"], "bold")
        value_label.pack(anchor="w", pady=(11, 2))
        detail_label = self._label(card, detail, 8, self.C["dim"])
        detail_label.pack(anchor="w")
        card.value_label = value_label
        card.detail_label = detail_label
        return card

    def _layer(self, parent, title, status, color):
        row = tk.Frame(parent, bg=self.C["surface"])
        row.pack(fill="x", pady=7)
        dot = tk.Canvas(row, width=9, height=9, bg=self.C["surface"], highlightthickness=0)
        dot.pack(side="left", padx=(0, 8), pady=2)
        dot.create_oval(1, 1, 8, 8, fill=color, outline=color)
        labels = tk.Frame(row, bg=self.C["surface"])
        labels.pack(side="left", fill="x", expand=True)
        self._label(labels, title, 9, self.C["text"]).pack(anchor="w")
        self._label(labels, status, 8, color, "bold").pack(anchor="w", pady=(2, 0))

    def _set_nav(self, selected):
        for name, btn in self.nav_buttons.items():
            active = name == selected
            btn.configure(bg=self.C["surface2"] if active else self.C["sidebar"],
                          fg=self.C["amber"] if active else self.C["muted"],
                          font=("Segoe UI", 10, "bold" if active else "normal"))

    def _navigate(self, name):
        self.active_nav = name
        self._set_nav(name)
        if self.quarantine_frame is not None:
            self.quarantine_frame.pack_forget()
        if name == "Quarantine":
            self.dashboard.pack_forget()
            self.page_title.config(text="Quarantine")
            self.page_subtitle.config(text="Review detections, move selected files, restore or permanently delete.")
            self._show_quarantine()
            return
        self.dashboard.pack(fill="both", expand=True)
        if name == "Overview":
            self.page_title.config(text="Overview")
            self.page_subtitle.config(text="Your local security snapshot.")
        elif name == "Scan center":
            self.page_title.config(text="Scan center")
            self.page_subtitle.config(text="Choose a folder and run an on-demand scan.")
            self.path_entry.focus_set()
        elif name == "Scan history":
            self.page_title.config(text="Scan history")
            self.page_subtitle.config(text="The current session's scanner output is shown in Recent activity.")
        elif name == "Settings":
            self.page_title.config(text="Settings")
            self.page_subtitle.config(text="Scanner and signature database status.")
            engine_status = "Bundled ClamAV engine detected." if self.engine else "Bundled ClamAV engine is missing. Download the latest verified HexoShield Windows package; a separate ClamAV installation is not required."
            messagebox.showinfo("Settings", "HexoShield includes its ClamAV scanning engine in the Windows package.\n\n" + engine_status + "\n\nSignature databases are downloaded from the project GitHub release and verified before installation.")

    def _show_quarantine(self):
        if self.quarantine_frame is None:
            self.quarantine_frame = tk.Frame(self.main, bg=self.C["bg"])
            intro = self._panel(self.quarantine_frame, padx=18, pady=14)
            intro.pack(fill="x", pady=(0, 12))
            self._label(intro, "Manual file handling", 13, self.C["text"], "bold").pack(anchor="w")
            self._label(intro, "Detected files stay untouched until you select Quarantine. Restore never overwrites an existing file.", 9, self.C["muted"], wraplength=760, justify="left").pack(anchor="w", pady=(5, 0))
            panel = self._panel(self.quarantine_frame, padx=10, pady=10)
            panel.pack(fill="both", expand=True)
            columns = ("kind", "path", "threat", "size")
            self.quarantine_tree = ttk.Treeview(panel, columns=columns, show="headings", selectmode="extended", height=16)
            self.quarantine_tree.heading("kind", text="STATUS")
            self.quarantine_tree.heading("path", text="FILE / ORIGINAL LOCATION")
            self.quarantine_tree.heading("threat", text="DETECTION")
            self.quarantine_tree.heading("size", text="SIZE")
            self.quarantine_tree.column("kind", width=105, stretch=False)
            self.quarantine_tree.column("path", width=420)
            self.quarantine_tree.column("threat", width=220)
            self.quarantine_tree.column("size", width=90, anchor="e", stretch=False)
            scroll = ttk.Scrollbar(panel, orient="vertical", command=self.quarantine_tree.yview, style="Hexo.Vertical.TScrollbar")
            self.quarantine_tree.configure(yscrollcommand=scroll.set)
            self.quarantine_tree.pack(side="left", fill="both", expand=True)
            scroll.pack(side="right", fill="y")
            actions = tk.Frame(self.quarantine_frame, bg=self.C["bg"])
            actions.pack(fill="x", pady=(12, 0))
            self._button(actions, "Move selected to quarantine", self._quarantine_selected, True).pack(side="left")
            self._button(actions, "Restore selected", self._restore_selected).pack(side="left", padx=8)
            self._button(actions, "Delete permanently", self._delete_selected).pack(side="left")
            self._button(actions, "Refresh", self._refresh_quarantine).pack(side="right")
        self.quarantine_frame.pack(fill="both", expand=True)
        self._refresh_quarantine()

    def _refresh_quarantine(self):
        if self.quarantine_tree is None:
            return
        for item in self.quarantine_tree.get_children():
            self.quarantine_tree.delete(item)
        for index, detection in enumerate(self.detections):
            self.quarantine_tree.insert("", "end", iid=f"detection:{index}",
                values=("DETECTED", detection["path"], detection["threat"], "—"))
        try:
            entries = list_entries()
        except Exception as exc:
            self._log(f"Could not read quarantine index: {exc}")
            entries = []
        for entry in entries:
            self.quarantine_tree.insert("", "end", iid=f"quarantine:{entry['id']}",
                values=("QUARANTINED", entry["original_path"], entry["threat"], f"{entry['size']} B"))

    def _quarantine_selected(self):
        selected = self.quarantine_tree.selection() if self.quarantine_tree else ()
        targets = [item for item in selected if item.startswith("detection:")]
        if self.scanning or self.updating:
            messagebox.showinfo("Operation in progress", "Wait for the current scan or update to finish before changing files.")
            return
        if not targets:
            messagebox.showinfo("Select a detection", "Select one or more DETECTED rows first.")
            return
        if not messagebox.askyesno("Move to quarantine", f"Move {len(targets)} selected file(s) out of their original locations and into local quarantine?"):
            return
        for item in targets:
            index = int(item.split(":", 1)[1])
            if index >= len(self.detections):
                continue
            detection = self.detections[index]
            try:
                quarantine_file(detection["path"], detection["threat"])
                self._log(f"Quarantined: {detection['path']}")
                self.detections[index] = None
            except Exception as exc:
                messagebox.showerror("Quarantine failed", f"{detection['path']}\n\n{exc}")
        self.detections = [item for item in self.detections if item is not None]
        self._refresh_quarantine()

    def _restore_selected(self):
        selected = self.quarantine_tree.selection() if self.quarantine_tree else ()
        targets = [item.split(":", 1)[1] for item in selected if item.startswith("quarantine:")]
        if self.scanning or self.updating:
            messagebox.showinfo("Operation in progress", "Wait for the current scan or update to finish before changing files.")
            return
        if not targets:
            messagebox.showinfo("Select a quarantined item", "Select one or more QUARANTINED rows first.")
            return
        for ident in targets:
            try:
                restored = restore_file(ident)
                self._log(f"Restored: {restored}")
            except Exception as exc:
                messagebox.showerror("Restore failed", str(exc))
        self._refresh_quarantine()

    def _delete_selected(self):
        selected = self.quarantine_tree.selection() if self.quarantine_tree else ()
        targets = [item.split(":", 1)[1] for item in selected if item.startswith("quarantine:")]
        if not targets:
            messagebox.showinfo("Select a quarantined item", "Select one or more QUARANTINED rows first.")
            return
        if not messagebox.askyesno("Delete permanently", f"Permanently delete {len(targets)} selected quarantined file(s)? This cannot be undone."):
            return
        for ident in targets:
            try:
                delete_file(ident)
                self._log(f"Permanently deleted quarantine item {ident}")
            except Exception as exc:
                messagebox.showerror("Delete failed", str(exc))
        self._refresh_quarantine()

    def _parse_detection(self, line):
        return parse_detection(line)

    def _record_detection(self, detection):
        if not any(item["path"] == detection["path"] and item["threat"] == detection["threat"] for item in self.detections):
            self.detections.append(detection)
        if self.active_nav == "Quarantine":
            self._refresh_quarantine()

    def _find_engine(self):
        # Frozen builds search beside the onedir executable and inside
        # PyInstaller's extraction directory. They never depend on system PATH.
        return find_clamav_engine(app_file=__file__)

    def _refresh_engine(self):
        self.engine = self._find_engine()
        if self.engine:
            self.engine_var.set("●  LOCAL ENGINE FOUND")
            self.engine_pill.configure(fg=self.C["green"])
            self._log(f"ClamAV scanner found: {self.engine}")
        else:
            self.engine_var.set("●  ENGINE NOT FOUND")
            self.engine_pill.configure(fg=self.C["amber"])
            self._log("Bundled ClamAV scanner was not found. This Windows package may be incomplete; download the latest verified HexoShield package. No separate ClamAV installation is required.")
        self._refresh_database_status()

    def _refresh_database_status(self):
        if not hasattr(self, "db_card"):
            return
        signatures_ready = database_ready()
        if signatures_ready:
            self.db_card.value_label.configure(text="Ready")
            self.db_card.detail_label.configure(text="Verified GitHub signatures installed")
        else:
            self.db_card.value_label.configure(text="Not installed")
            self.db_card.detail_label.configure(text="Click Update signatures to download")
        if hasattr(self, "scan_btn"):
            self.scan_btn.configure(state="normal" if signatures_ready and bool(self.engine) else "disabled")

    def _start_update(self):
        if self.updating or self.scanning:
            return
        self.updating = True
        self.update_btn.configure(state="disabled", text="Updating…")
        self.scan_btn.configure(state="disabled")
        self.status_var.set("Connecting to the HexoShield GitHub database…")
        self._log("Starting GitHub signature database update.")
        threading.Thread(target=self._update_worker, daemon=True).start()

    def _update_worker(self):
        try:
            result = download_and_install_database(
                progress=lambda message: self.root.after(0, self._update_progress, message)
            )
            self.root.after(0, self._update_finished, True, result)
        except Exception as exc:
            self.root.after(0, self._update_finished, False, str(exc))

    def _update_progress(self, message):
        self.status_var.set(message)
        self._log(message)

    def _update_finished(self, success, result):
        self.updating = False
        self.update_btn.configure(state="normal", text="↓  Update signatures")
        self._refresh_database_status()
        if success:
            self.status_var.set("Signature database update completed.")
            self._log("Signature database update completed successfully.")
            messagebox.showinfo("Update completed", "All three ClamAV databases were downloaded, verified, and installed.")
        else:
            self.status_var.set("Signature update failed.")
            self._log(f"Signature update failed: {result}")
            messagebox.showerror("Update failed", str(result))


    def _log(self, message):
        stamp = datetime.now().strftime("%H:%M:%S")
        if hasattr(self, "output"):
            self.output.configure(state="normal")
            self.output.insert("end", f"{stamp}   {message}\n")
            self.output.see("end")
            self.output.configure(state="disabled")

    def _browse(self):
        selected = filedialog.askdirectory(title="Choose a folder to scan")
        if selected:
            self.path_var.set(selected)

    def _start_scan(self):
        if self.scanning or self.updating:
            return
        if not database_ready():
            messagebox.showwarning("Signatures not installed",
                "Click Update signatures first. HexoShield needs its verified GitHub database before scanning.")
            return
        if not self.engine:
            messagebox.showwarning("ClamAV not found",
                "The bundled ClamAV engine is missing. Download the latest verified HexoShield Windows package. No separate ClamAV installation is required.")
            return
        target = os.path.abspath(os.path.expanduser(self.path_var.get().strip()))
        if not os.path.isdir(target):
            messagebox.showerror("Invalid folder", "Choose an existing folder.")
            return
        self.scanning = True
        self.detections = []
        self.scan_started = datetime.now()
        self.scan_btn.configure(state="disabled", text="Scanning…")
        self.update_btn.configure(state="disabled")
        self.stop_btn.configure(state="normal")
        self.status_var.set("Scanning selected folder…")
        self._log(f"Starting recursive scan: {target}")
        threading.Thread(target=self._worker, args=(target,), daemon=True).start()

    def _worker(self, target):
        try:
            command = [
                self.engine, "--recursive", "--infected", "--no-summary",
                f"--database={database_dir()}",
                target,
            ]
            run_env = os.environ.copy()
            engine_dir = str(Path(self.engine).resolve().parent)
            if os.name == "nt":
                run_env["PATH"] = engine_dir + os.pathsep + run_env.get("PATH", "")
            else:
                bundled_lib = str(Path(engine_dir) / "lib")
                if Path(bundled_lib).is_dir():
                    run_env["LD_LIBRARY_PATH"] = bundled_lib + os.pathsep + run_env.get("LD_LIBRARY_PATH", "")
            proc = subprocess.Popen(
                command,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, errors="replace", env=run_env
            )
            self.process = proc
            detected_count = 0
            for line in proc.stdout:
                clean = line.rstrip()
                if clean:
                    self.root.after(0, self._log, clean)
                    detection = self._parse_detection(clean)
                    if detection:
                        detected_count += 1
                        self.root.after(0, self._record_detection, detection)
            code = proc.wait()
            if code == 0:
                summary, count = "Scan completed. ClamAV reported no infected files.", "0"
            elif code == 1:
                summary, count = "Scan completed. Review the detected files in Quarantine.", str(detected_count)
            else:
                summary, count = f"Scanner exited with code {code}. Check ClamAV configuration.", "Unknown"
            self.root.after(0, self._finish, summary, count)
        except Exception as exc:
            self.root.after(0, self._finish, f"Scan could not complete: {exc}", "Unknown")

    def _finish(self, summary, count):
        self._log(summary)
        self.status_var.set(summary)
        self.scanning = False
        self.process = None
        self.scan_btn.configure(state="normal", text="▶  Start scan")
        self.update_btn.configure(state="normal")
        self.stop_btn.configure(state="disabled")
        self.last_card.value_label.configure(text=datetime.now().strftime("%H:%M"))
        self.threat_card.value_label.configure(text=count)
        self.last_result = datetime.now().strftime("%H:%M")
        if self.active_nav == "Quarantine":
            self._refresh_quarantine()

    def _stop_scan(self):
        if self.process and self.scanning:
            self.process.terminate()
            self._log("Stop requested. Waiting for scanner to exit…")
            self.status_var.set("Stopping scan…")


if __name__ == "__main__":
    root = tk.Tk()
    app = HexoShieldApp(root)
    root.mainloop()
