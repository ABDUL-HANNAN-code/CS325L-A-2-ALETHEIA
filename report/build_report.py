#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build report/ALETHEIA-OS-Report.pdf from the repository.

    python3 report/build_report.py [--out FILE]
    python3 report/build_report.py --diagram FILE     # architecture diagram only

Needs ReportLab (apt: python3-reportlab). Result tables are computed from the
CSV files in graphs/, so the report always matches the measured data.
"""
from __future__ import annotations

import argparse
import csv
import statistics
from pathlib import Path

from reportlab.lib import colors
from reportlab.lib.enums import TA_CENTER, TA_LEFT, TA_RIGHT
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import cm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas as pdfcanvas
from reportlab.platypus import (
    BaseDocTemplate, CondPageBreak, Flowable, Frame, Image, KeepTogether,
    NextPageTemplate, PageBreak, PageTemplate, Paragraph, Preformatted,
    Spacer, Table, TableStyle,
)
from reportlab.platypus.tableofcontents import TableOfContents

ROOT = Path(__file__).resolve().parents[1]
GRAPHS = ROOT / "graphs"
ASSETS = ROOT / "report" / "assets"
W = 17.0 * cm

INK = colors.HexColor("#1b2430")
MUTED = colors.HexColor("#5a6675")
LINE = colors.HexColor("#cfd7e0")
PALE = colors.HexColor("#f4f6f9")
NAVY = colors.HexColor("#12233a")
AMBER, AMBER_BG = colors.HexColor("#a15c00"), colors.HexColor("#fff6e6")
# One colour per member, used for every box, heading rule and table header.
M1, M1_BG = colors.HexColor("#2b6ca3"), colors.HexColor("#e4eef8")
M2, M2_BG = colors.HexColor("#2f7d32"), colors.HexColor("#e6f2e1")
M3, M3_BG = colors.HexColor("#b85f00"), colors.HexColor("#fbeedd")

F, FB, FI, FM = "Helvetica", "Helvetica-Bold", "Helvetica-Oblique", "Courier"


def fonts() -> None:
    global F, FB, FI, FM
    sets = [
        ("/mnt/c/Windows/Fonts", "segoeui.ttf", "segoeuib.ttf", "segoeuii.ttf", "consola.ttf"),
        ("/usr/share/fonts/truetype/dejavu", "DejaVuSans.ttf", "DejaVuSans-Bold.ttf",
         "DejaVuSans.ttf", "DejaVuSansMono.ttf"),
    ]
    for base, *names in sets:
        paths = [Path(base) / n for n in names]
        if all(p.exists() for p in paths):
            for alias, p in zip(("Body", "BodyB", "BodyI", "Mono"), paths):
                pdfmetrics.registerFont(TTFont(alias, str(p)))
            pdfmetrics.registerFontFamily("Body", normal="Body", bold="BodyB",
                                          italic="BodyI", boldItalic="BodyB")
            F, FB, FI, FM = "Body", "BodyB", "BodyI", "Mono"
            return


S: dict[str, ParagraphStyle] = {}


def styles() -> None:
    def add(name, **k):
        k.setdefault("fontName", F)
        k.setdefault("textColor", INK)
        S[name] = ParagraphStyle(name, **k)
    add("body", fontSize=10, leading=14.6, spaceAfter=7)
    add("h1", fontName=FB, fontSize=19, leading=24, spaceAfter=10, textColor=NAVY)
    add("h2", fontName=FB, fontSize=12.5, leading=16, spaceBefore=11, spaceAfter=5, textColor=NAVY, keepWithNext=1)
    add("bul", fontSize=10, leading=14.2, leftIndent=13, bulletIndent=2, spaceAfter=3.5)
    add("cell", fontSize=8.7, leading=11.6)
    add("cellr", fontSize=8.7, leading=11.6, alignment=TA_RIGHT)
    add("headr", fontName=FB, fontSize=8.7, leading=11.6, textColor=colors.white, alignment=TA_RIGHT)
    add("head", fontName=FB, fontSize=8.7, leading=11.6, textColor=colors.white)
    add("cap", fontSize=8.5, leading=11.5, textColor=MUTED, spaceBefore=4, spaceAfter=10)
    add("code", fontName=FM, fontSize=8, leading=10.8)
    add("note", fontSize=9.4, leading=13.2)
    add("toc1", fontSize=10, leading=16)
    add("toc2", fontSize=8.8, leading=11.8, leftIndent=18, textColor=MUTED)


def c(text: str) -> str:
    return f'<font name="{FM}" size="90%">{text}</font>'.replace(' size="90%"', "")


def P(t, s="body"):
    return Paragraph(t, S[s])


def bullets(items):
    return [Paragraph(t, S["bul"], bulletText="•") for t in items]


class Heading(Paragraph):
    def __init__(self, text, level, color=None):
        super().__init__(text, S["h1" if level == 0 else "h2"])
        self.toc, self.level, self.rule = text, level, color

    def draw(self):
        if self.rule:
            self.canv.setFillColor(self.rule)
            self.canv.rect(-12, 4, 4, self.height - 6, stroke=0, fill=1)
        super().draw()


def H1(t, color=None):
    return Heading(t, 0, color)


def H2(t):
    return Heading(t, 1)


def table(head, rows, widths, color=NAVY, right=()):
    tot = sum(widths)
    widths = [w * W / tot for w in widths]
    data = [[P(h, "headr" if i in right else "head") for i, h in enumerate(head)]]
    for r in rows:
        data.append([P(str(x), "cellr" if i in right else "cell") for i, x in enumerate(r)])
    t = Table(data, colWidths=widths, repeatRows=1, hAlign="LEFT")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, 0), color),
        ("VALIGN", (0, 0), (-1, -1), "TOP"),
        ("LINEBELOW", (0, 1), (-1, -1), 0.4, LINE),
        ("LEFTPADDING", (0, 0), (-1, -1), 6), ("RIGHTPADDING", (0, 0), (-1, -1), 6),
        ("TOPPADDING", (0, 0), (-1, -1), 4), ("BOTTOMPADDING", (0, 0), (-1, -1), 4.5),
    ]))
    return t


def boxed(flow, bg, border):
    t = Table([[flow]], colWidths=[W], hAlign="LEFT")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), bg), ("LINEBEFORE", (0, 0), (0, -1), 2.5, border),
        ("LEFTPADDING", (0, 0), (-1, -1), 10), ("RIGHTPADDING", (0, 0), (-1, -1), 9),
        ("TOPPADDING", (0, 0), (-1, -1), 7), ("BOTTOMPADDING", (0, 0), (-1, -1), 8),
    ]))
    return [t, Spacer(1, 9)]


def note(text):
    return boxed(P(text, "note"), AMBER_BG, AMBER)


def code(text, color=MUTED):
    return boxed(Preformatted(text.strip("\n"), S["code"]), PALE, color)


_n = {"f": 0, "t": 0}


def fig(flow, text):
    _n["f"] += 1
    return KeepTogether([flow, P(f"<b>Figure {_n['f']}.</b> {text}", "cap")])


def tcap(text):
    _n["t"] += 1
    para = P(f"<b>Table {_n['t']}.</b> {text}", "cap")
    para.keepWithNext = 1
    return para


def shot(name, text, h=860):
    p = ASSETS / name
    return fig(Image(str(p), width=W, height=W * h / 1280), text)


def chart(name, text):
    return fig(Image(str(GRAPHS / name), width=W * .7, height=W * .7 * 4.6 / 8.2), text)


# ------------------------------------------------------------------ diagrams
class Diagram(Flowable):
    def __init__(self, width, height, fn):
        super().__init__()
        self.width, self.height, self.fn = width, height, fn

    def wrap(self, *_):
        return self.width, self.height

    def draw(self):
        self.fn(self.canv)


def box(cv, x, y, w, h, title, lines=(), col=NAVY, bg=PALE, size=9):
    cv.setStrokeColor(col), cv.setFillColor(bg), cv.setLineWidth(1.1)
    cv.roundRect(x, y, w, h, 4, stroke=1, fill=1)
    total = size + len(lines) * 10
    ty = y + h / 2 + total / 2 - size + 1
    cv.setFillColor(INK), cv.setFont(FB, size)
    cv.drawCentredString(x + w / 2, ty, title)
    cv.setFont(F, 7.4), cv.setFillColor(MUTED)
    for i, ln in enumerate(lines):
        cv.drawCentredString(x + w / 2, ty - 11 - i * 10, ln)


def arrow(cv, pts, col=INK, dash=False, both=False):
    import math
    cv.saveState()
    cv.setStrokeColor(col), cv.setFillColor(col), cv.setLineWidth(1)
    if dash:
        cv.setDash(3, 2)
    for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
        cv.line(x1, y1, x2, y2)
    cv.setDash()

    def tip(a, b):
        ang = math.atan2(b[1] - a[1], b[0] - a[0])
        p = cv.beginPath()
        p.moveTo(*b)
        for d in (2.75, -2.75):
            p.lineTo(b[0] + 6 * math.cos(ang + d), b[1] + 6 * math.sin(ang + d))
        p.close()
        cv.drawPath(p, stroke=0, fill=1)
    tip(pts[-2], pts[-1])
    if both:
        tip(pts[1], pts[0])
    cv.restoreState()


def label(cv, x, y, text, align="c", col=MUTED, size=7.2, font=None):
    cv.setFont(font or F, size), cv.setFillColor(col)
    for i, ln in enumerate(text.split("\n")):
        {"c": cv.drawCentredString, "l": cv.drawString, "r": cv.drawRightString}[align](x, y - i * 9, ln)


def architecture(cv):
    X3, X2, X1 = 0, 158, 372
    label(cv, 55, 318, "Member 3: Acquisition", col=M3, size=10, font=FB)
    label(cv, 241, 318, "Member 2: Chain of custody", col=M2, size=10, font=FB)
    label(cv, 427, 318, "Member 1: Verification", col=M1, size=10, font=FB)
    box(cv, X3, 208, 110, 62, "aletheia (CLI)", ["source identity check", "starts acq_worker"], M3, M3_BG)
    box(cv, X2, 208, 166, 62, "custodyd", ["listener + checkpoint threads", "SQLite case DB, hash-chained journal"], M2, M2_BG)
    box(cv, X1, 208, 110, 62, "aletheia-verify", ["compares digests", "starts verify_worker"], M1, M1_BG)
    box(cv, X3, 102, 110, 56, "acq_worker", ["reader + writer threads", "ring buffer"], M3, M3_BG)
    box(cv, X2, 102, 74, 56, "protect_ctl", ["sets the flag"], M2, M2_BG)
    box(cv, X2 + 92, 102, 74, 56, "chain_check", ["recomputes", "the chain"], M2, M2_BG)
    box(cv, X1, 102, 110, 56, "verify_worker", ["SHA-256 thread", "BLAKE2b thread"], M1, M1_BG)
    box(cv, X3, 6, 110, 48, "Source", ["file or block device,", "opened read-only"], M3, M3_BG)
    box(cv, X2, 6, 166, 48, "Linux block layer", ["aletheia_protected flag in sysfs", "(custom patch, extra feature)"], M2, M2_BG)
    box(cv, X1, 6, 110, 48, "Dashboard, report", ["and Qt tabs read", "the case DB"], M1, M1_BG)
    arrow(cv, [(55, 270), (55, 292), (427, 292), (427, 270)])
    label(cv, 241, 296, "evidence.fifo: image path, size, digest, result")
    arrow(cv, [(110, 244), (158, 244)]), label(cv, 134, 249, "custody.fifo", size=6.6)
    label(cv, 134, 234, "acquisition\nrecord", size=6.6)
    arrow(cv, [(372, 244), (324, 244)]), label(cv, 348, 249, "custody.fifo", size=6.6)
    label(cv, 348, 234, "audit\nevent", size=6.6)
    for x, p, what in ((X3, "P1", "progress,\nresult"), (X1, "P2", "digests,\nstatus")):
        arrow(cv, [(x + 32, 208), (x + 32, 158)]), label(cv, x + 28, 181, "fork\nexec", "r", size=6.8)
        arrow(cv, [(x + 60, 158), (x + 60, 208)]), label(cv, x + 65, 186, "pipe " + p + "\n" + what, "l", size=6.8)
    arrow(cv, [(X2 + 112, 208), (X2 + 112, 158)]), label(cv, X2 + 108, 181, "fork\nexec", "r", size=6.8)
    arrow(cv, [(X2 + 140, 158), (X2 + 140, 208)]), label(cv, X2 + 145, 186, "pipe P3\nvalid?", "l", size=6.8)
    arrow(cv, [(X2 + 37, 158), (X2 + 37, 208)]), label(cv, X2 + 33, 186, "custody\n.fifo", "r", size=6.6)
    arrow(cv, [(55, 54), (55, 102)]), label(cv, 60, 75, "read-only I/O", "l")
    arrow(cv, [(X2 + 37, 102), (X2 + 37, 54)]), label(cv, X2 + 42, 75, "sysfs write", "l")
    arrow(cv, [(158, 30), (110, 30)], M2, True), label(cv, 134, 35, "blocks writes", col=M2, size=6.6)
    arrow(cv, [(324, 30), (372, 30)], M2, True), label(cv, 348, 35, "state", col=M2, size=6.6)


def two_threads(cv):
    box(cv, 0, 30, 92, 40, "Image file", ["evidence/EV-001.raw"], M1, colors.white)
    box(cv, 135, 56, 120, 38, "SHA-256 thread", ["own descriptor, 512 KB stack"], M1, M1_BG)
    box(cv, 135, 6, 120, 38, "BLAKE2b thread", ["own descriptor, 512 KB stack"], M1, M1_BG)
    box(cv, 300, 30, 76, 40, "Result struct", ["mutex"], M1, colors.white)
    box(cv, 412, 30, 70, 40, "Main thread", ["waits, joins"], M1, M1_BG)
    arrow(cv, [(92, 55), (113, 55), (113, 75), (135, 75)]), arrow(cv, [(92, 45), (113, 45), (113, 25), (135, 25)])
    arrow(cv, [(255, 75), (278, 75), (278, 57), (300, 57)]), arrow(cv, [(255, 25), (278, 25), (278, 43), (300, 43)])
    arrow(cv, [(376, 50), (412, 50)]), label(cv, 394, 76, "sem_done × 2")


def hash_chain(cv):
    for i, (t, ev) in enumerate((("Entry 1", "CASE_OPENED"), ("Entry 2", "EVIDENCE_ACQUIRED"), ("Entry 3", "EVIDENCE_VERIFIED"))):
        x = i * 172
        box(cv, x, 6, 138, 66, t + ": " + ev, ["prev_hash = " + ("64 zeroes" if i == 0 else f"hash of entry {i}"),
            "ts | actor | event | subject | detail", "hash = H(all fields above)"], M2, M2_BG, 7.6)
        if i:
            arrow(cv, [(x - 34, 39), (x, 39)])


def ring(cv):
    box(cv, 0, 26, 64, 40, "Source", ["read()"], M3, colors.white)
    box(cv, 92, 26, 82, 40, "Reader thread", ["1 MB stack"], M3, M3_BG)
    for i in range(4):
        box(cv, 210 + i * 25, 30, 24, 32, str(i), (), M3, M3_BG if i < 2 else colors.white)
    box(cv, 346, 26, 70, 40, "Writer thread", ["and SHA-256"], M3, M3_BG)
    box(cv, 438, 26, 44, 40, "Image", ["write()"], M3, colors.white)
    for a, b in ((64, 92), (174, 210), (310, 346), (416, 438)):
        arrow(cv, [(a, 46), (b, 46)])
    label(cv, 260, 72, "4 slots × 1 MiB; a mutex guards head, tail and byte count")
    label(cv, 190, 14, "waits on sem_empty"), label(cv, 330, 14, "waits on sem_full")


def lifecycle(cv):
    xs = [32, 136, 240, 345, 450]
    names = [("aletheia", M3, M3_BG), ("acq_worker", M3, M3_BG), ("custodyd", M2, M2_BG),
             ("aletheia-verify", M1, M1_BG), ("verify_worker", M1, M1_BG)]
    top = 232
    for x, (n, col, bg) in zip(xs, names):
        cv.setStrokeColor(LINE), cv.setLineWidth(1), cv.line(x, 4, x, top)
        box(cv, x - 37, top, 74, 20, n, (), col, bg, 8)
    for i, (a, b, t, col) in enumerate((
        (0, 1, "1  fork, exec", M3), (1, 0, "2  P1: PROGRESS, RESULT", M3),
        (0, 2, "3  custody.fifo: EVIDENCE_ACQUIRED, digest, source identity", M3),
        (0, 3, "4  evidence.fifo: image path, size, digest, complete", M3),
        (3, 4, "5  fork, exec", M1), (4, 3, "6  P2: both digests", M1),
        (3, 2, "7  custody.fifo: EVIDENCE_VERIFIED", M1),
        (2, 2, "8  checkpoint: chain_check over P3, result stored", M2))):
        y = top - 24 - i * 27
        if a == b:
            cv.setFillColor(col), cv.circle(xs[a], y, 3, stroke=0, fill=1)
            label(cv, xs[a] + 9, y - 2.5, t, "l", INK, 7.4)
        else:
            arrow(cv, [(xs[a], y), (xs[b], y)], col)
            mid = (xs[a] + xs[b]) / 2
            w = pdfmetrics.stringWidth(t, F, 7.4) + 6
            cv.setFillColor(colors.white), cv.rect(mid - w / 2, y + 3, w, 10, stroke=0, fill=1)
            label(cv, mid, y + 5, t, "c", INK, 7.4)


# ------------------------------------------------------------------ data
def medians(name, xk, yk):
    agg = {}
    with open(GRAPHS / name, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            agg.setdefault(float(r[xk]), {}).setdefault(r["algo"], []).append(float(r[yk]))
    return {x: {a: statistics.median(v) for a, v in d.items()} for x, d in sorted(agg.items())}


def results(name, xk, yk, xhead, unit, la, lb, digits, color):
    med = medians(name, xk, yk)
    rows = [[f"{int(x):,}", f"{v['A']:.{digits}f}", f"{v['B']:.{digits}f}", f"{v['A'] / v['B']:.2f}×"]
            for x, v in med.items()]
    return table([xhead, f"A: {la} ({unit})", f"B: {lb} ({unit})", "A ÷ B"], rows, [3, 4.5, 4.5, 2.5], color, (0, 1, 2, 3))


# ------------------------------------------------------------------ content
def story():
    s = []
    a = s.append
    e = s.extend

    # cover -------------------------------------------------------------
    a(Spacer(1, 11.4 * cm))
    a(table(["Member", "Reg. No.", "Module owned"], [
        ["Abdul Sami Umer (Member 1)", "242757", "Verification, reports, dashboard"],
        ["Abdul Hannan Muzaffar (Member 2)", "242709", "Chain of custody and case service"],
        ["Muhammad Ahmed (Member 3)", "242727", "Evidence acquisition"]], [6, 2.4, 7]))
    a(Spacer(1, .7 * cm))
    a(P("CS-325L Operating Systems Lab, section V-A<br/>Department of Computer Science, Air University, Islamabad<br/>December 2026"))
    a(NextPageTemplate("body"))
    a(PageBreak())

    a(P("Contents", "h1"))
    toc = TableOfContents()
    toc.levelStyles = [S["toc1"], S["toc2"]]
    toc.dotsMinLevel = 0
    a(toc)
    a(PageBreak())

    # 1 -----------------------------------------------------------------
    a(H1("1. Overview"))
    a(P("ALETHEIA OS copies evidence disks, proves the copies are intact, and keeps a record of "
        "everything done to them that cannot be edited without detection. It targets Debian 13 and is "
        "written in C11, with a Qt 6 desktop window and a local web dashboard. The name is the Greek word for truth."))
    a(P("A forensic image is only useful in court if three questions can be answered. Each question is "
        "one member's module, and each module is a separate Linux process:"))
    a(table(["Question", "Module", "How it is answered"], [
        ["Is this a true copy of the source?", "Member 3: acquisition", "The source is opened read-only, copied, and hashed with SHA-256 during the copy. Its identity is recorded."],
        ["Who handled it, and when?", "Member 2: custody", "Every event goes into a journal where each entry contains the hash of the one before it."],
        ["Has the copy changed since?", "Member 1: verification", "The image is hashed again and compared with the digest taken at acquisition."]], [4.2, 3.8, 8]))
    a(Spacer(1, 8))
    a(P("Two kernel parts support the modules. Each member added one system call to xv6, and the group's extra "
        "feature is a Linux block-layer patch that write-protects an evidence device."))
    a(H2("Status at submission"))
    a(table(["Part", "Status", "Evidence"], [
        ["Three modules, M1 to M7", "Working", "Integration, unit and source-identity suites all pass"],
        ["Integration", "Working", "Live run in section 6.3; one Ctrl+C stops everything in order, section 6.4"],
        ["xv6 system calls", "Working", "All three test programs pass in QEMU; all four patches apply to clean xv6"],
        ["Extra feature", "Working in a virtual machine", "Patched kernel and live image built and booted; all four write attempts blocked (sections 6.5, 7.3)"]],
        [4, 5, 7]))
    a(PageBreak())

    # 2 -----------------------------------------------------------------
    a(H1("2. System design"))
    a(fig(Diagram(W, 332, architecture), "Processes and channels. Solid arrows are fork/exec, pipes, FIFOs or file access; "
          "dashed arrows are the kernel protection flag. Colours mark the owner and are used throughout."))
    a(P("Each module follows one pattern: a long-lived parent starts a short-lived worker with <b>fork</b> and "
        "<b>exec</b>, reads its result from a pipe, and collects its exit status with <b>waitpid</b>. "
        "A crash in a worker therefore cannot take down the service that started it."))
    a(H2("2.1 Why pipes and FIFOs"))
    a(P("Parent and worker share an ancestor, so they use unnamed pipes. The three services start independently "
        "and have no common parent, so they need a name in the file system to find each other, which is what a FIFO gives them."))
    a(tcap("Channels and message formats. Every message is one line of text with fields separated by |."))
    a(table(["Channel", "Direction", "Message"], [
        ["Pipe P1", "acq_worker → aletheia", c("PROGRESS|bytes|total") + "<br/>" + c("RESULT|OK|sha256|bytes|dest")],
        ["Pipe P2", "verify_worker → aletheia-verify", c("PROGRESS|bytes|total") + "<br/>" + c("RESULT|OK|sha256|blake2b|bytes")],
        ["Pipe P3", "chain_check → custodyd", c("CHAIN|valid|entries|tail|algo=A") + "<br/>" + c("CHAIN|broken|seq|expected|found|algo=A")],
        ["evidence.fifo", "aletheia → aletheia-verify", c("EVIDENCE|case-dir|case|id|image|size|sha256|status")],
        ["custody.fifo", "aletheia, aletheia-verify, protect_ctl → custodyd", c("EVENT|actor|event|subject|detail")]], [2.6, 5, 9]))
    a(H2("2.2 Case database"))
    a(P("Each case is a folder with one SQLite file, " + c("case.db") + ". It runs in WAL mode with "
        + c("synchronous=FULL") + ", so a committed event survives a crash."))
    a(table(["Table", "Holds"], [
        ["cases", "Case ID, examiner, folder, chain algorithm (A or B, fixed at creation)"],
        ["evidence", "Source, destination, size, status, both digests, source identity, protection state"],
        ["custody", "The hash-chained journal: time, actor, event, subject, detail, prev_hash, hash"],
        ["checkpoints", "Time, entry count, tail hash and result of each chain check"],
        ["protection", "Last recorded protection state of each device"]], [3, 13]))
    a(Spacer(1, 6))
    a(P("An evidence row has one of five outcomes: <b>complete</b> (copied), <b>verified</b>, <b>mismatch</b>, "
        "<b>partial</b> (copy interrupted) or <b>failed</b> (something broke). Keeping <b>failed</b> apart from "
        "<b>mismatch</b> matters: a crashed program must never be reported as tampered evidence."))
    a(PageBreak())

    # 3 -----------------------------------------------------------------
    a(H1("3. Module 1: Verification, reports and dashboard", M1))
    a(P("<b>Owner:</b> Abdul Sami Umer (242757). <b>Folder:</b> " + c("module1-242757/") + ", " + c("app/verificationtab.cpp")))
    a(P("This module proves that an image has not changed. " + c("aletheia-verify") + " waits for requests, starts one "
        + c("verify_worker") + " per image, and compares the new digests with the ones recorded at acquisition."))
    a(tcap("Module 1 against the specification."))
    a(table(["", "What was built", "Where"], [
        ["M1", "Forks and execs one worker per image; waitpid checks the exit status", c("run_verify_worker()")],
        ["M2", "Pipe P2 from the worker; reads evidence.fifo, writes custody.fifo", c("handle_request()")],
        ["M3", "SIGINT and SIGTERM are forwarded to the worker and recorded as an operational failure; SIGPIPE ignored", c("on_signal()")],
        ["M4", "SHA-256 and BLAKE2b threads with 512 KB stacks, both joined", c("sha_thread()") + ", " + c("blake_thread()")],
        ["M5", "Semaphore counts finished threads; mutex guards the shared result", c("wait_done()") + ", " + c("store_digest()")],
        ["M6", "A: digests one after another. B: digests in parallel", c("--algo A|B")],
        ["M7", "Case overview, match or mismatch, timeline, report download", "Member 1 tab"],
        ["xv6", "fcrc(path, crc) with test program vcheck", c("xv6/fcrc.c")]], [1.2, 9.8, 5], M1))
    a(H2("3.1 How it works"))
    a(fig(Diagram(W, 102, two_threads), "Algorithm B. Each thread opens the image itself, so neither waits for the other's reads."))
    a(P("Each hash thread keeps its own file descriptor and buffer, and shares only the result struct. A thread posts "
        + c("sem_done") + " when it finishes. The main thread waits twice, then joins both. If the two threads counted "
        "different numbers of bytes, the file changed while it was being read and the worker reports a failure."))
    e(code("""
pthread_attr_setstacksize(&attr, HASH_STACK);              /* 512 KB, non-default */
pthread_create(&t1, &attr, sha_thread, &v);
pthread_create(&t2, &attr, blake_thread, &v);
for (int i = 0; i < threads_expected; i++)
    wait_done(&v.done);                                    /* one post per thread */
pthread_join(t1, NULL);
pthread_join(t2, NULL);
""", M1))
    a(H2("3.2 Experiment: sequential or parallel hashing"))
    a(tcap("Verification time by image size, median of 5 runs."))
    a(results("verify_results.csv", "size_mb", "seconds", "Image (MiB)", "s", "one thread", "two threads", 4, M1))
    a(Spacer(1, 8))
    a(chart("verify_time.png", "Verification time against image size. Raw runs are in graphs/verify_results.csv."))
    a(P("Two threads are 1.3 to 1.4 times faster at every size. The gain stays below 2, which suggests the digests do not "
        "cost the same: the total is set by the slower one, so the faster thread finishes early and waits."))
    a(H2("3.3 Report, dashboard and tab"))
    a(P("The HTML and JSON reports recompute the whole chain rather than trusting the stored result, and escape all "
        "user-supplied text. The web dashboard binds only to 127.0.0.1. Any request that changes state must carry an "
        + c("X-Aletheia") + " header and a local Host header, so another website open in the browser cannot trigger it."))
    a(H2("3.4 xv6: fcrc"))
    a(P(c("fcrc(char *path, uint *crc)") + " computes the CRC32 of a file inside the kernel. It looks up the inode, locks "
        "it, reads 512 bytes at a time with " + c("readi()") + " and returns the result with " + c("copyout()") + ", because the "
        "kernel must not write to a user pointer directly. " + c("vcheck") + " computes the same CRC in user space and compares the two."))
    e(code("$ vcheck README\nvcheck: README user=7AD084BA kernel=7AD084BA\nvcheck: PASS", M1))
    a(shot("tab1.png", "Member 1's tab on a live case. EV-001 matches. EV-002 was cut short after copying and is reported as a mismatch. EV-003 was interrupted, so it was never accepted as complete."))
    a(PageBreak())

    # 4 -----------------------------------------------------------------
    a(H1("4. Module 2: Chain of custody and case service", M2))
    a(P("<b>Owner:</b> Abdul Hannan Muzaffar (242709). <b>Folder:</b> " + c("module2-242709/") + ", " + c("app/custodytab.cpp")))
    a(P("This module records what happened to the evidence. " + c("custodyd") + " receives events from the other "
        "modules, adds them to a hash-chained journal, and regularly has the whole chain checked by a separate program."))
    a(tcap("Module 2 against the specification."))
    a(table(["", "What was built", "Where"], [
        ["M1", "Forks and execs one chain_check per checkpoint; waitpid reads the exit code", c("run_chain_check()")],
        ["M2", "Reads custody.fifo; pipe P3 carries valid or broken", c("listener_thread()")],
        ["M3", "SIGTERM: stop, commit the queue, write a final checkpoint. SIGUSR1: log status. SIGPIPE ignored", c("on_signal()") + ", " + c("main()")],
        ["M4", "Listener thread; checkpoint thread created detached", c("checkpoint_thread()")],
        ["M5", "Semaphores count queued events and free slots; one mutex for the queue, one for the journal and SQLite handle", c("enqueue_line()") + ", " + c("g_db_lock")],
        ["M6", "A: SHA-256 links. B: BLAKE2b-256 links", c("db_chain_hash()")],
        ["M7", "Case list, custody history, chain status, last checkpoint", "Member 2 tab"],
        ["xv6", "protect(path) with test program ptest", c("xv6/protect.c")]], [1.2, 9.8, 5], M2))
    a(H2("4.1 The hash chain"))
    a(fig(Diagram(W, 80, hash_chain), "Each entry includes the hash of the entry before it. The first entry uses 64 zeroes."))
    a(P("Changing any old entry changes its hash, which no longer matches the next entry's " + c("prev_hash") + ". "
        + c("chain_check") + " recomputes every link from the start and names the first one that fails. The test suite "
        "edits entry 2 of a copied database and gets " + c("CHAIN|broken|2|…") + " back."))
    a(P("The chain shows that a record was edited. It does not stop someone who can rewrite the whole database from "
        "recomputing every hash. Copying the latest checkpoint hash somewhere else would close that gap."))
    a(H2("4.2 Threads and shutdown"))
    a(P("The listener thread only reads the FIFO and fills a queue of 1,024 slots, so a slow disk write does not hold up "
        "the senders. The main thread takes events from the queue and commits each in its own transaction. The checkpoint "
        "thread is detached because nothing needs its return value; a separate semaphore, " + c("g_ck_done") + ", tells the main "
        "thread when it has stopped. Without that, the database could be closed while a checkpoint was still using it."))
    e(code("""
while (sem_trywait(&g_ls_done) != 0) {   /* listener is emptying the FIFO       */
    wait_pending(50);
    drain_queue();                       /* keep journaling until it is done    */
}
pthread_join(listener, NULL);
drain_queue();
while (sem_wait(&g_ck_done) != 0 && errno == EINTR)
    ;                                    /* detached thread has finished        */
do_checkpoint();                         /* final checkpoint, then close the DB */
""", M2))
    a(P("Stopping must not lose events that were already sent. The daemon opens its FIFO for reading and writing, so it would "
        "never see end-of-file. On SIGTERM the listener switches to a read-only descriptor and removes the FIFO's name. New senders "
        "then write to the journal themselves, and the listener reads until every earlier sender has closed, for at most 3 seconds."))
    a(H2("4.3 Experiment: SHA-256 or BLAKE2b links"))
    a(tcap("Time to check the whole chain, median of 5 runs."))
    a(results("chain_results.csv", "entries", "milliseconds", "Entries", "ms", "SHA-256", "BLAKE2b", 2, M2))
    a(Spacer(1, 8))
    a(chart("chain_time.png", "Chain check time against journal length. Raw runs are in graphs/chain_results.csv."))
    a(P("Up to about 1,000 entries the two are within a millisecond of each other, because starting the program and opening SQLite "
        "take most of the time. At 20,000 entries and above, hashing dominates and BLAKE2b is about 1.3 times faster."))
    a(H2("4.4 xv6: protect"))
    a(P(c("protect(char *path)") + " adds a file's inode number to a kernel table guarded by a spinlock. "
        + c("write") + ", " + c("open") + " with " + c("O_TRUNC") + " and " + c("unlink") + " check the table and return -1 for a "
        "listed inode. Using the inode number means a second hard link to the file is protected too. The table is in memory, so protection lasts until reboot."))
    e(code("$ ptest\nptest: protect enforced write=-1 O_TRUNC=rejected unlink=rejected\nptest: PASS", M2))
    a(shot("tab2.png", "Member 2's tab: case list, custody history, chain status, checkpoints and the Protect and Unprotect controls."))
    a(PageBreak())

    # 5 -----------------------------------------------------------------
    a(H1("5. Module 3: Evidence acquisition", M3))
    a(P("<b>Owner:</b> Muhammad Ahmed (242727). <b>Folder:</b> " + c("module3-242727/") + ", " + c("app/acquisitiontab.cpp")))
    a(P("This module makes the copy. The " + c("aletheia") + " command checks the source and destination, then starts "
        + c("acq_worker") + ", which copies and hashes in one pass."))
    a(tcap("Module 3 against the specification."))
    a(table(["", "What was built", "Where"], [
        ["M1", "Forks and execs one worker per source; waitpid collects the status", c("cmd_acquire()")],
        ["M2", "Pipe P1 from the worker; writes custody.fifo and evidence.fifo", c("protocol_send_evidence()")],
        ["M3", "SIGINT and SIGTERM stop the worker, which flushes, closes and renames the image to .partial; SIGCHLD reaps the worker", c("forward_signal()") + ", " + c("on_sigchld()")],
        ["M4", "Reader thread with a 1 MB stack; writer thread", c("reader_thread()") + ", " + c("writer_thread()")],
        ["M5", "sem_empty and sem_full count ring slots; mutex guards head, tail and byte count", c("wait_slot()")],
        ["M6", "A: single read and write loop. B: two threads and a ring buffer", c("run_single()")],
        ["M7", "Source identity, destination, progress bar, bytes, status", "Member 3 tab"],
        ["xv6", "diskreads() with test program acqstat", c("xv6/bio.c")]], [1.2, 9.8, 5], M3))
    a(H2("5.1 The ring buffer"))
    a(fig(Diagram(W, 84, ring), "Algorithm B. The reader waits for an empty slot and the writer waits for a full one."))
    a(P("The semaphores decide <i>whether</i> a thread may continue; the mutex protects <i>which</i> slot it uses next. The "
        "disk read and write happen outside the mutex, so both can run at the same time. A slot of length zero marks the end "
        "of the source. Each wait has a 200 ms limit so that a thread notices a stop signal even if the other thread has gone."))
    a(H2("5.2 Checks before any copying"))
    e(bullets([
        "<b>Real path first.</b> Symbolic links are resolved before any check, so a link cannot hide what is being copied.",
        "<b>Never overwrite the source.</b> Device and inode numbers are compared, which also catches hard links. The worker repeats this check itself and creates the image with " + c("O_EXCL") + ".",
        "<b>Record the identity.</b> Size, inode and times for a file; vendor, model and serial number for a disk.",
        "<b>Fail closed.</b> A block device is refused unless the kernel reports it as protected (chapter 7)."]))
    a(H2("5.3 Interrupting a copy"))
    a(P("On Ctrl+C, the handler in " + c("aletheia") + " forwards SIGTERM to the worker, and the worker's handler only sets a "
        "flag. The threads see the flag and stop. The worker then calls " + c("fsync") + ", closes the image and renames it to "
        + c(".partial") + ". That work is kept out of the handler because functions such as " + c("printf") + " and " + c("malloc")
        + " are not safe to call there. In the live case, EV-003 was stopped at 58 of 700 MiB and recorded as partial."))
    a(H2("5.4 Experiment: one thread or a ring buffer"))
    a(tcap("Acquisition time by source size, median of 5 runs."))
    a(results("acquisition_results.csv", "size_mb", "seconds", "Source (MiB)", "s", "one thread", "ring buffer", 4, M3))
    a(Spacer(1, 8))
    a(chart("acquisition_time.png", "Acquisition time against source size. Raw runs are in graphs/acquisition_results.csv."))
    a(P("The ring buffer gives 10% at 128 MiB and nothing useful at small sizes. The tests ran on an in-memory file system, "
        "where reading is almost free, so there is little waiting for a second thread to hide. The writer also does all the "
        "hashing, so it is probably the bottleneck. A slow source disk would give the reader more to do in parallel, but we have not measured that."))
    a(H2("5.5 xv6: diskreads"))
    a(P(c("diskreads()") + " returns how many times " + c("bread()") + " had to go to the disk because a block was not in the buffer "
        "cache. The counter is updated under " + c("bcache.lock") + " since several processes can miss at once. " + c("acqstat")
        + " writes a 64-block file, more than the 30-block cache can hold, and reads it back: 64 blocks, 64 misses."))
    e(code("$ acqstat\nacqstat: before=198 after=262 delta=64\nacqstat: PASS", M3))
    a(shot("tab3.png", "Member 3's tab after an interrupted copy. The image is kept as .partial and the progress shows 8%."))
    a(PageBreak())

    # 6 -----------------------------------------------------------------
    a(H1("6. Integration"))
    a(P("The modules meet at three agreed points: the message formats in " + c("common/protocol.c") + ", the case database, "
        "and one Qt window with a tab per member."))
    a(H2("6.1 One image through the whole system"))
    a(fig(Diagram(W, 256, lifecycle), "What happens when an image is acquired with both services running."))
    a(tcap("Data exchanged between modules, as set out in the specification."))
    a(table(["From", "To", "Channel", "Data"], [
        ["Member 3", "Member 2", "custody.fifo", "Source identity and acquisition record"],
        ["Member 3", "Member 1", "evidence.fifo", "Image path, size, digest and acquisition result"],
        ["Member 1", "Member 2", "custody.fifo", "Verification status, digests and audit event"]], [2.5, 2.5, 3, 8]))
    a(H2("6.2 When a service is not running"))
    a(P("Opening a FIFO for writing blocks until a reader exists, so every send uses a non-blocking open with a short time limit. "
        "If " + c("custodyd") + " is not running, the sender writes the event to the journal itself inside an SQLite "
        "transaction, and the chain stays complete. If " + c("aletheia-verify") + " is not running, "
        + c("aletheia verify") + " starts it."))
    a(H2("6.3 Live run"))
    a(P("With " + c("custodyd") + " and " + c("aletheia-verify") + " running, a single acquisition command for a 20 MiB source "
        "produced the following without further input:"))
    e(code("""
custody      1  T                CASE_OPENED
             2  aletheia         EVIDENCE_ACQUIRED      (Member 3 to Member 2)
             3  aletheia-verify  EVIDENCE_VERIFIED      (Member 3 to 1, then 1 to 2)
evidence     E1  verified
checkpoints  valid, 2 entries;  valid, 3 entries
"""))
    a(P("Sending SIGINT to each service then stopped it cleanly with exit code 0. " + c("custodyd")
        + " logged <i>final checkpoint written; shutting down</i>. "))
    a(H2("6.4 Shutdown with one Ctrl+C"))
    a(P("Started with " + c("--start-services") + ", the window runs both services itself. A signal handler may not call Qt, so ours "
        "only writes one byte to a socket that the event loop watches. The window then stops a running command, "
        + c("aletheia-verify") + " and " + c("custodyd") + ", in that order, because the verifier's last audit event still needs the custody service:"))
    e(code("""
aletheia-gui: signal received, shutting down
aletheia-gui: aletheia-verify stopped (exit code 0)
aletheia-gui: custodyd stopped (exit code 0)
"""))
    a(P("The test suite checks that no process is left and that the chain is still valid."))
    a(H2("6.5 The live system"))
    a(P("Everything above is packed into one bootable image of 231 MiB: Debian 13, our patched Linux 6.12 kernel, and the ALETHEIA programs "
        "compiled inside Debian 13. " + c("build-live.sh") + " builds it and checks Debian's signature and every package checksum."))
    a(P("The first program to run at boot sets the protection flag on <b>every disk before anything is mounted</b>. The system then runs from the "
        "image and keeps its changes in memory, so the computer being examined is not altered. The window opens with both services running."))
    a(shot("live.png", "The live system in QEMU. EV-LIVE was acquired from a disk that was protected at boot, and verified by Member 1's service.", 800))
    a(P("In this test " + c("dd") + " to the disk failed with EROFS, the image was identical to the disk, and after power-off the disk's SHA-256 was unchanged."))
    a(PageBreak())

    # 7 -----------------------------------------------------------------
    a(H1("7. Extra feature: evidence write protection"))
    a(P("Connecting a suspect disk to a computer can change it: an accidental " + c("dd") + " or " + c("mkfs") + " destroys evidence. "
        "Our feature adds a flag to the Linux kernel that makes a whole disk and its partitions refuse writes until the flag is cleared. "
        "It is software protection and does not replace a hardware write blocker."))
    a(H2("7.1 The kernel patch"))
    a(P("The patch targets Linux 6.12, the Debian 13 kernel. It adds one field to " + c("struct gendisk") + ", the kernel's "
        "description of a disk, and exposes it as " + c("/sys/block/&lt;disk&gt;/aletheia_protected") + ". Partitions point to the "
        "same structure, so they are covered as well."))
    a(tcap("Where the kernel checks the flag."))
    a(table(["Check", "What it stops", "Result"], [
        [c("bdev_open()"), "Every attempt to open the disk for writing: dd, mkfs, partition tools, read-write mounts", "EROFS"],
        [c("submit_bio_noacct()"), "Every write request on its way to the driver, whoever sent it: file systems, mapped memory, write-back, stacked devices", "EIO"],
        [c("blkdev_write_iter()") + ", " + c("blkdev_fallocate()") + ", " + c("blkdev_common_ioctl()"), "write, fallocate, discard and zero-out through a descriptor opened before protection", "EROFS"]], [5.2, 8.8, 2]))
    a(Spacer(1, 6))
    a(P("The second check matters most. Our first version guarded only the device file, so a file system mounted from the disk could "
        "still write to it. All block writes pass through " + c("submit_bio_noacct()") + ", so one check there covers every route:"))
    e(code("""
static inline bool bio_aletheia_blocked(struct bio *bio)
{
    if (likely(!bdev_aletheia_protected(bio->bi_bdev)))
        return false;
    if (!op_is_write(bio_op(bio)))
        return false;
    if (op_is_flush(bio->bi_opf) && !bio_sectors(bio))
        return false;                     /* an empty flush writes no data */
    pr_warn_ratelimited("aletheia: blocked a write to protected device %pg\\n",
                        bio->bi_bdev);
    return true;
}
""", M2))
    a(H2("7.2 Each member's part"))
    a(table(["Member", "Part", "Where"], [
        ["Member 1", "Shows the protection state on the dashboard and records it in the report", c("server.py") + ", " + c("report.py")],
        ["Member 2", "Kernel patch, sysfs attribute, and the protect_ctl tool with Protect and Unprotect buttons", c("extra-feature/kernel/") + ", " + c("protect_ctl.c")],
        ["Member 3", "Reads the flag before acquisition and refuses an unprotected disk", c("protection_required()")]], [2.3, 8.7, 5]))
    a(H2("7.3 Experiment: protected or unprotected"))
    a(P("Four kinds of write were tried on a scratch device, first unprotected and then protected. A program's error message is not proof, "
        "so an attempt counts as blocked only if the program failed <b>and</b> the SHA-256 of the raw data stayed the same."))
    a(fig(Image(str(GRAPHS / "protection_matrix.png"), width=W * .62, height=W * .62 * 576 / 1088),
          "Measured on Linux 6.12.0-aletheia in QEMU/KVM. Raw results are in graphs/protection_experiment.csv."))
    a(H2("7.4 Trying to get around it"))
    a(P("A second test tries indirect routes on a disk with a partition and an ext4 file system. It reads the kernel's own count of "
        "sectors written to the disk, so even a single write would show."))
    a(tcap("Indirect write attempts on a protected disk."))
    a(table(["Route", "Outcome", "Sectors written"], [
        ["dd to a partition; wipefs; deleting the partition", "Refused", "0"],
        ["Read-write mount and creating a file", "Mounted read-only; file refused", "0"],
        ["Descriptor opened, or memory mapped, before protection", "Write fails", "0"],
        ["File system mounted before protection, then unmounted", "Write fails", "0"],
        ["Loop device stacked on the disk", "Write fails", "0"],
        ["Read-only mount with an unfinished journal", "Mount refused", "0 (<b>72 unprotected</b>)"]], [8, 4.8, 3.2]))
    a(Spacer(1, 6))
    a(P("The last row is the practical reason for this feature. A disk taken from a running computer has an unfinished journal, and "
        "Linux replays it <b>even for a read-only mount</b>. That mount wrote 72 sectors to the unprotected disk. With protection it "
        "wrote none, and " + c("mount -o ro,noload") + " then reads the files."))
    a(H2("7.5 Failing closed"))
    a(P("Acquisition of a block device goes ahead only if the flag reads exactly 1. A flag of 0, a missing attribute or an "
        "unreadable one are all treated as unprotected, so an ordinary kernel gives a refusal and not a false sense of safety. "
        "A third test runs the whole sequence on a 64 MiB disk in the virtual machine:"))
    e(code("""
Member 3: unprotected disk refused (fail closed)
Member 2: protect_ctl turned protection on;  dd refused
Member 3: protected disk acquired;  image is identical to the disk
     identity: block;/dev/sdb;size=67108864;disk=sdb;vendor=QEMU;...;serial=ALETHEIA-EVID-2
Member 1: image verified;  protection state is in the report
Member 2: writes work again after protection is turned off
"""))
    a(PageBreak())

    # 8 -----------------------------------------------------------------
    a(H1("8. Testing"))
    a(P(c("make test") + " runs the integration, unit and source-identity suites. " + c("make xv6-test") + " boots xv6 in QEMU and runs "
        "the three test programs. " + c("make vm-test") + " boots the patched Linux kernel and runs the extra-feature tests. All of them passed on 19 December 2026 on Ubuntu 24.04 under WSL2."))
    a(tcap("The six key test cases from the specification."))
    a(table(["Owner", "Test", "Observed", "Result"], [
        ["Member 1", "Verify an unchanged image", "Digests match Python's hashlib; EVIDENCE_VERIFIED in the journal", "Pass"],
        ["Member 1", "Truncate an image, then verify", "Status mismatch; VERIFICATION_MISMATCH recorded; not accepted", "Pass"],
        ["Member 2", "dd write to a protected device", "dd fails with EROFS; data unchanged; sysfs flag reads 1 (patched kernel, QEMU)", "Pass"],
        ["Member 2", "SIGTERM to custodyd during journal writes", "1,200 events in flight, 1,200 journaled; final checkpoint written; chain valid after restart", "Pass"],
        ["Member 3", "Acquire to a valid destination", "Image identical to the source; identity and metadata recorded", "Pass"],
        ["Member 3", "Ctrl+C during acquisition", "Worker stops; image kept as .partial; never reported complete", "Pass"]], [2, 4.6, 7.2, 2.4]))
    a(H2("Other tests"))
    e(bullets([
        "<b>Operational failure is not tampering.</b> Stopping verification halfway records failed and no mismatch event.",
        "<b>Restored image.</b> After a mismatch, putting the original bytes back makes the image verify again.",
        "<b>Whole-application shutdown.</b> One SIGINT to the window ends all three programs, and no process is left.",
        "<b>Journal tampering.</b> Editing a copied database breaks the chain at the edited entry.",
        "<b>Source identity.</b> Symbolic links, hard links, relative paths, directories and FIFOs are handled or refused.",
        "<b>Dashboard.</b> Outside addresses, missing headers and path traversal are rejected.",
        "<b>Reports.</b> 13 Python unit tests cover chain checks, HTML escaping and the dashboard's guards.",
        "<b>xv6 patches.</b> Each member's patch and the combined patch apply to the original xv6 source."]))
    a(H2("How the timings were taken"))
    a(P("AMD Ryzen 5 7430U, 3.6 GiB of memory, WSL2 kernel 6.18, gcc 13.3. Files were kept in memory ("
        + c("/dev/shm") + ") and read once beforehand, so the figures compare the algorithms and not the disk. One warm-up run was "
        "discarded, then five runs were timed with the order of A and B alternating. Full details are in " + c("graphs/environment.txt") + "."))
    a(PageBreak())

    # 9 -----------------------------------------------------------------
    a(H1("9. Member contributions"))
    a(P("Each member owns one module in full, including its GUI tab, experiment and xv6 system call, plus one part of the extra feature."))
    a(table(["Member", "Module", "xv6", "Extra feature"], [
        ["<b>Abdul Sami Umer</b><br/>242757", "verify_worker, aletheia-verify, report generator, web dashboard and their unit tests", "fcrc, vcheck", "Protection state on the dashboard and in the report"],
        ["<b>Abdul Hannan Muzaffar</b><br/>242709", "SQLite case database, custodyd, chain_check, custody tab", "protect, ptest", "Kernel patch, protect_ctl, experiment scripts, live-build scripts"],
        ["<b>Muhammad Ahmed</b><br/>242727", "aletheia command, acq_worker, source identity checks, acquisition tab", "diskreads, acqstat", "Protection check before acquisition"]], [4, 6, 2.6, 4.4]))
    a(H2("Shared parts"))
    a(P("The common library, main window, experiment harness, shared tests and documents were integrated by Muhammad Ahmed. "
        "The three xv6 changes were also committed together in that integration, so the Git history shows one author for them; "
        "ownership above follows the specification and the individual patch files in " + c("patches/") + "."))
    a(H2("Outside work used"))
    e(bullets([
        "<b>xv6</b> is the MIT teaching kernel (mit-pdos/xv6-public), imported in one commit before our additions. Its licence is kept.",
        "<b>Linux 6.12</b> (kernel.org) and <b>Debian 13</b> packages make up the live system; our change is the patch in extra-feature/kernel/.",
        "<b>SQLite, Qt 6 and the Python standard library</b> are used as libraries.",
        "<b>SHA-256 and BLAKE2b</b> in " + c("common/") + " follow FIPS 180-4 and RFC 7693, and are tested against Python's hashlib."]))

    # 10 ----------------------------------------------------------------
    a(Spacer(1, 8))
    a(CondPageBreak(10 * cm))
    a(H1("10. Known limitations"))
    a(P("These remain. Five others that we found by testing beyond the standard suites were fixed before submission; docs/spec-compliance.md lists them with their tests."))
    a(table(["Limitation", "Effect", "Fix"], [
        ["Protection is software only", "Commands sent straight to the drive (SCSI pass-through) and other hardware are not stopped", "Filter pass-through commands; use a hardware write blocker for real cases"],
        ["Tested in virtual machines only", "Physical disks and USB adapters have not been tried", "Repeat the tests on a spare disk"],
        ["Protection ends at reboot", "The flag is kept in memory. The live system sets it on every disk at boot; an installed system starts unprotected", "Store the serial numbers of evidence disks and protect them at start-up"],
        ["No login on the dashboard", "Any user of the same computer can open it", "Add a session token"]], [4.6, 6, 6]))
    a(PageBreak())

    # appendix ----------------------------------------------------------
    a(H1("Appendix: Build and run"))
    a(P("On Ubuntu 24.04 or Debian 13:"))
    e(code("""
sudo apt install build-essential libsqlite3-dev python3 python3-matplotlib \\
                 python3-reportlab qt6-base-dev gcc-multilib qemu-system-x86

make                 # programs and GUI, into build/
make test            # integration, unit and source-identity tests
make xv6-test        # boots xv6 and runs vcheck, ptest and acqstat
make experiments     # repeats the timing experiments

# extra feature: build the patched kernel, then test it in QEMU
bash extra-feature/vm/build-kernel.sh linux-6.12
make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage
sudo bash extra-feature/live-build/build-live.sh linux-6.12/arch/x86/boot/bzImage
"""))
    a(P("A complete session, with the two services in their own terminals:"))
    e(code("""
build/aletheia init cases/CASE-1 --case-id CASE-1 --examiner "Your Name"
build/aletheia daemon cases/CASE-1 --interval 30          # terminal 2
build/aletheia verify-service cases/CASE-1                # terminal 3

build/aletheia acquire cases/CASE-1 source.raw --id EV-001 --label "USB stick"
build/aletheia status cases/CASE-1
build/aletheia custody-check cases/CASE-1
build/aletheia report cases/CASE-1 --format html --out report.html
build/aletheia-gui --cases-root cases --start-services    # window and services together
"""))
    a(P("To run xv6 by hand: " + c("make -C xv6 qemu-nox") + ", then " + c("vcheck README") + ", " + c("ptest") + " and "
        + c("acqstat") + " at its prompt. Ctrl+A then X leaves QEMU."))
    a(H2("Repository layout"))
    a(table(["Folder", "Contents"], [
        ["app/", "Shared Qt window and one tab per member"],
        ["module1-242757/, module2-242709/, module3-242727/", "One folder per member"],
        ["common/", "Message formats, hashing and process helpers"],
        ["extra-feature/", "Kernel patch, experiment and live-system build scripts"],
        ["xv6/, patches/", "Teaching kernel with our changes; member and combined patches"],
        ["graphs/, tests/, docs/, report/", "Measured data and charts, tests, design notes, this report"]], [6.5, 9.5]))
    a(H2("References"))
    e(bullets([
        "R. Cox, F. Kaashoek, R. Morris, <i>xv6: a simple, Unix-like teaching operating system</i>, MIT PDOS.",
        "NIST FIPS 180-4, <i>Secure Hash Standard</i>; RFC 7693, <i>The BLAKE2 Cryptographic Hash and MAC</i>.",
        "Linux kernel 6.12 source: block/bdev.c, block/blk-core.c, block/fops.c, block/genhd.c, block/ioctl.c, include/linux/blkdev.h.",
        "Linux manual pages: pipe(7), fifo(7), signal-safety(7), pthread_attr_setstacksize(3), sem_overview(7).",
        "SQLite documentation, <i>Write-Ahead Logging</i>."]))
    return s


# ------------------------------------------------------------------ document
class Doc(BaseDocTemplate):
    def afterFlowable(self, fl):
        if isinstance(fl, Heading):
            key = f"h{self.seq.nextf('h')}"
            self.canv.bookmarkPage(key)
            self.canv.addOutlineEntry(fl.toc, key, fl.level, closed=1)
            if fl.level == 0 or fl.toc[0].isdigit():      # numbered sections only
                self.notify("TOCEntry", (fl.level, fl.toc, self.page, key))


def cover(cv, doc):
    w, h = A4
    cv.setFillColor(NAVY), cv.rect(0, h - 12.2 * cm, w, 12.2 * cm, stroke=0, fill=1)
    x = 2 * cm
    cv.setFillColor(colors.white)
    cv.setFont(FB, 40), cv.drawString(x, h - 6 * cm, "ALETHEIA OS")
    cv.setFont(F, 15), cv.drawString(x, h - 7.1 * cm, "Debian-based digital forensics live system")
    cv.setFont(F, 11), cv.setFillColor(colors.HexColor("#b9c8da"))
    cv.drawString(x, h - 8.7 * cm, "Evidence acquisition, chain of custody, verification")
    cv.drawString(x, h - 9.35 * cm, "and kernel-level write protection")
    cv.setFillColor(colors.white), cv.setFont(FB, 11), cv.drawString(x, h - 3 * cm, "Operating Systems Lab: Semester Project Report")
    for i, col in enumerate((M1, M2, M3)):
        cv.setFillColor(col), cv.rect(i * w / 3, h - 12.45 * cm, w / 3, .25 * cm, stroke=0, fill=1)


def page(cv, doc):
    w, _ = A4
    cv.setStrokeColor(LINE), cv.setLineWidth(.5), cv.line(2 * cm, 1.55 * cm, w - 2 * cm, 1.55 * cm)
    cv.setFont(F, 8), cv.setFillColor(MUTED)
    cv.drawString(2 * cm, 1.1 * cm, "ALETHEIA OS: Semester Project Report")
    cv.drawRightString(w - 2 * cm, 1.1 * cm, str(doc.page))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", default=str(ROOT / "report" / "ALETHEIA-OS-Report.pdf"))
    ap.add_argument("--diagram")
    args = ap.parse_args()
    fonts()
    styles()
    if args.diagram:
        cv = pdfcanvas.Canvas(args.diagram, pagesize=(W + 12, 336))
        cv.translate(6, 3)
        architecture(cv)
        cv.save()
        return 0
    doc = Doc(args.out, pagesize=A4, title="ALETHEIA OS: Semester Project Report",
              author="Abdul Sami Umer, Abdul Hannan Muzaffar, Muhammad Ahmed",
              subject="CS-325L Operating Systems Lab")
    frame = Frame(2 * cm, 1.8 * cm, W, A4[1] - 3.6 * cm, 0, 0, 0, 0)
    doc.addPageTemplates([PageTemplate("cover", [frame], onPage=cover), PageTemplate("body", [frame], onPage=page)])
    doc.multiBuild(story())
    print("wrote", args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
