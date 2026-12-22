import re, sys, math
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import getSampleStyleSheet, ParagraphStyle
from reportlab.lib import colors
from reportlab.lib.units import cm
from reportlab.platypus import SimpleDocTemplate, Paragraph, Spacer, Table, TableStyle
from reportlab.graphics.shapes import Drawing, Rect, String, Line
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
# usage: python make_step4b.py data_run_results.txt devscene_results.txt out.pdf
DATA, DEV, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
D = "/usr/share/fonts/truetype/dejavu/"
for n, f in (("DV", "DejaVuSans"), ("DVB", "DejaVuSans-Bold"), ("DVI", "DejaVuSans-Oblique"), ("DVBI", "DejaVuSans-BoldOblique")):
    pdfmetrics.registerFont(TTFont(n, D + f + ".ttf"))
pdfmetrics.registerFontFamily("DV", normal="DV", bold="DVB", italic="DVI", boldItalic="DVBI")

# ------------------------------------------------ instructor-dataset runs (the baseline)
txt = open(DATA, encoding="utf-8", errors="replace").read()
def g(p, b): return float(re.search(p, b).group(1))
blocks = re.split(r"(?m)^--- run \d+.*$", txt)[1:]
R = [dict(read=g(r"read dataset\s*:\s*([\d.]+)", b), setup=g(r"setup/input\s*:\s*([\d.]+)", b), bc=g(r"boundary\s*:\s*([\d.]+)", b),
          sten=g(r"stencil\s*:\s*([\d.]+)", b), stats=g(r"hourly stats\s*:\s*([\d.]+)", b), io=g(r"\(I/O\)\s*:\s*([\d.]+)", b),
          tot=g(r"TOTAL wall time\s*:\s*([\d.]+)", b)) for b in blocks]
nrun = len(R); best = min(R, key=lambda r: r["tot"])
hdr = re.search(r"\((\d+)x\d+, dx=([\d.]+) m\) \| (\d+) members \| (\d+) h \| steps/h=(\d+) dt=([\d.]+) s \| total steps=(\d+)", txt)
N0, DX0, MEM0, HRS, SPH0, DT0, STEPS0 = int(hdr.group(1)), hdr.group(2), int(hdr.group(3)), int(hdr.group(4)), int(hdr.group(5)), hdr.group(6), int(hdr.group(7))
UPD0 = float(re.search(r"cell updates\s*:\s*([\d.e+]+)", txt).group(1))
summ = re.search(r"sum=([\d.]+)\s+L2=([\d.]+)\s+min=([\d.]+)\s+max=([\d.]+)", txt).groups()
hashes = sorted(set(re.findall(r"hash=([0-9a-f]+)", txt)))
date = re.search(r"serial on instructor dataset, (.+?) ===", txt).group(1)
def stat(v):
    n = len(v); m = sum(v) / n; sd = math.sqrt(sum((x - m) ** 2 for x in v) / (n - 1)) if n > 1 else 0.0
    return min(v), m, sd, max(v)
TOT = stat([r["tot"] for r in R])
ROWS0 = N0 * N0 * HRS
R64 = UPD0 / best["sten"]                      # stencil rate in the fastest run
C_READ = best["read"] / ROWS0                  # seconds per CSV row (reading + parsing)
C_STATS = best["stats"] / (MEM0 * HRS * N0 * N0)
T_OUT = best["io"]; T_REST = best["setup"] - best["read"] + best["bc"]

# ------------------------------------------------ development-scene runs (larger grids, same kernel)
dt_ = open(DEV, encoding="utf-8", errors="replace").read()
def grab(pat, s=dt_, default=""):
    m = re.search(pat, s); return m.group(1).strip() if m else default
hw = {"CPU": grab(r"CPU\s*:\s*(.+)"), "Cores": grab(r"cores\s*:\s*(.+)"), "RAM": grab(r"RAM\s*:\s*(.+)"), "OS": grab(r"OS\s*:\s*(.+)")}
compiler = grab(r"--- compiler ---\s*\n(.+)"); compile_cmd = grab(r"compile command:\s*(.+)")
n_pass = len(re.findall(r"\[PASS\]", dt_)); n_fail = len(re.findall(r"\[FAIL\]", dt_))
dev = {}
for b in re.split(r"(?m)^=== tier ", dt_)[1:]:
    h = re.match(r"(\w+), (\d+) members, 48 h, (\d+) runs", b)
    if not h: continue
    runs = [(float(a), float(c)) for a, c, d in re.findall(r"run \d+: total=([\d.]+)s stencil=([\d.]+)s stats=([\d.]+)s", b)]
    upd = float(grab(r"cell updates\s*:\s*([\d.e+\-]+)", b, "nan")); st_ = float(grab(r"time stencil\s*:\s*([\d.]+)", b, "nan"))
    stt = float(grab(r"time hourly stats\s*:\s*([\d.]+)", b, "nan"))
    n_ = int(re.search(r"\((\d+)x\d+, dx", b).group(1))
    dev[h.group(1)] = dict(members=int(h.group(2)), n=n_, tot=min(r[0] for r in runs), sten=min(r[1] for r in runs), U=upd, stats=stt, nruns=len(runs))
for k, d in dev.items(): d["R"] = d["U"] / d["sten"]
RL = dev["L"]["R"]                                # stencil rate measured on the largest grid we ran
CS_DEV = sum(dev[t]["stats"] / (dev[t]["members"] * 48 * dev[t]["n"] ** 2) for t in ("S", "M")) / 2

# ------------------------------------------------ model
def steps_for(N, umax=3.4 + 0.75, vmax=1.8 + 0.75):
    dx = 120000.0 / N; dtmax = 0.9 / ((umax + vmax) / dx + 4.0 * 50.0 / (dx * dx)); sph = math.ceil(3600.0 / dtmax); return sph, sph * 48
def model(N, m, Rr, parts=False):
    sph, steps = steps_for(N)
    st = m * N * N * steps / Rr; rd = N * N * 48 * C_READ; sx = m * N * N * 48 * C_STATS
    tot = st + rd + sx + T_OUT + T_REST
    return (tot, st, rd, sx) if parts else tot
TARGET = 54 * 60.0
def fmt_t(s):
    if s < 120: return "%.1f s" % s
    if s < 7200: return "%.1f min" % (s / 60)
    return "%.1f h" % (s / 3600)

# ------------------------------------------------ styles
ss = getSampleStyleSheet(); NAVY = colors.HexColor("#1f3a5f")
base = ParagraphStyle("base", parent=ss["Normal"], fontName="DV", fontSize=9, leading=13)
small = ParagraphStyle("small", parent=base, fontSize=7.8, leading=10.5)
cell = ParagraphStyle("cell", parent=base, fontSize=7.8, leading=10.5); cellb = ParagraphStyle("cellb", parent=cell, fontName="DVB")
h1 = ParagraphStyle("h1", parent=base, fontName="DVB", fontSize=14, leading=18, spaceBefore=14, spaceAfter=6, textColor=NAVY, keepWithNext=1)
h2 = ParagraphStyle("h2", parent=base, fontName="DVB", fontSize=11, leading=14, spaceBefore=8, spaceAfter=3, textColor=NAVY, keepWithNext=1)
title = ParagraphStyle("title", parent=base, fontName="DVB", fontSize=22, leading=26, textColor=NAVY, spaceAfter=4)
bul = ParagraphStyle("bul", parent=base, leftIndent=14, bulletIndent=2, spaceAfter=2)
cap = ParagraphStyle("cap", parent=small, alignment=1, textColor=colors.HexColor("#444444"), spaceAfter=6)
W = A4[0] - 4 * cm
def P(t, s=base): return Paragraph(t, s)
def B(t): return Paragraph(t, bul, bulletText="\u2022")
def tbl(rows, widths, header=True):
    data = [[Paragraph(str(c), cellb if (header and i == 0) else cell) for c in r] for i, r in enumerate(rows)]
    t = Table(data, colWidths=widths, repeatRows=1 if header else 0)
    st = [("GRID", (0, 0), (-1, -1), 0.4, colors.HexColor("#9aa5b1")), ("VALIGN", (0, 0), (-1, -1), "TOP"),
          ("LEFTPADDING", (0, 0), (-1, -1), 4), ("RIGHTPADDING", (0, 0), (-1, -1), 4), ("TOPPADDING", (0, 0), (-1, -1), 3), ("BOTTOMPADDING", (0, 0), (-1, -1), 3)]
    if header: st.append(("BACKGROUND", (0, 0), (-1, 0), colors.HexColor("#e3eaf3")))
    t.setStyle(TableStyle(st)); return t
def txt_(d, x, y, s, size=8, bold=False, anchor="start", col=colors.black):
    d.add(String(x, y, s, fontName="DVB" if bold else "DV", fontSize=size, textAnchor=anchor, fillColor=col))

PHASES = [("read", "Reading CSV files", "#a86aa8"), ("sten", "Stencil update", "#2f6fb3"), ("stats", "Hourly statistics", "#e0a030"),
          ("io", "Output (I/O)", "#7d9a4a"), ("rest", "Setup, boundary", "#c0504d")]
def parts_of(r): return dict(read=r["read"], sten=r["sten"], stats=r["stats"], io=r["io"], rest=r["tot"] - r["read"] - r["sten"] - r["stats"] - r["io"])
def fig_breakdown():
    dr = Drawing(W, 3.2 * cm); x0, wbar = 70, W - 90; y = 48; x = x0; pr = parts_of(best)
    txt_(dr, x0 - 6, y + 6, "Fastest run", 8.5, True, "end")
    for key, name, col in PHASES:
        w = wbar * pr[key] / best["tot"]
        dr.add(Rect(x, y, w, 22, fillColor=colors.HexColor(col), strokeColor=colors.white, strokeWidth=0.5))
        pc = 100 * pr[key] / best["tot"]
        if pc >= 5: txt_(dr, x + w / 2, y + 8, "%.0f%%" % pc, 8, True, "middle", colors.white)
        x += w
    lx = x0
    for key, name, col in PHASES:
        dr.add(Rect(lx, 14, 8, 8, fillColor=colors.HexColor(col), strokeColor=colors.HexColor(col))); txt_(dr, lx + 11, 14, name, 7); lx += 16 + 5.2 * len(name)
    return dr
def fig_runs():
    dr = Drawing(W, 4.3 * cm); x0 = 40; vals = [r["tot"] for r in R]; mx = max(vals) * 1.15; h = 80; pw = W - 80
    dr.add(Line(x0, 25, x0, 25 + h, strokeColor=colors.black, strokeWidth=0.6)); dr.add(Line(x0, 25, x0 + pw, 25, strokeColor=colors.black, strokeWidth=0.6))
    bw = pw / (len(vals) * 1.6)
    for i, v in enumerate(vals):
        bx = x0 + 12 + i * bw * 1.6; bh = h * v / mx
        dr.add(Rect(bx, 25, bw, bh, fillColor=colors.HexColor("#2f6fb3"), strokeColor=colors.HexColor("#2f6fb3")))
        txt_(dr, bx + bw / 2, 25 + bh + 3, "%.3f" % v, 7.5, False, "middle"); txt_(dr, bx + bw / 2, 14, "run %d" % (i + 1), 7, False, "middle")
    txt_(dr, x0 + pw / 2, 25 + h + 12, "Total wall time of each run (s), instructor dataset %d x %d, %d members" % (N0, N0, MEM0), 8, True, "middle")
    return dr

# ------------------------------------------------ document
d_ = []
d_ += [P("CC425 SmogCast", title), P("Phase 1 \u2013 Step 4: Baseline Characterization (A1.4)", ParagraphStyle("st", parent=base, fontSize=13, leading=17)), Spacer(1, 4),
       tbl([["Group name", "______________________ (write by hand)"], ["Members", "Muskan Naqvi (S2023266142)<br/>Saira Manzoor (F2023266757)<br/>Amna Faheem (F2025439008)"],
            ["Measurements taken", date + " (instructor dataset); larger-grid runs earlier the same week"], ["Deliverable", "04_Baseline_Performance.pdf"]], [4 * cm, W - 4 * cm], header=False)]

d_ += [P("1. Measurement setup", h1),
       tbl([["Item", "Value"], ["CPU", hw["CPU"]], ["Cores", hw["Cores"]], ["RAM", hw["RAM"]], ["Operating system", hw["OS"]], ["Compiler", compiler],
            ["Compile command", compile_cmd],
            ["Program", "serial.cpp, single thread. %d of %d self-tests passed on this laptop (run with the previous build; the stencil kernel has not changed since)." % (n_pass, n_pass + n_fail)],
            ["Input data", "The instructor's synthetic dataset (<i>generate_smogcast_dataset.py</i>, seed 42): %d &times; %d cells, %d hours, read from initial_conditions.csv and hourly_forcing.csv with the option <i>--data</i>." % (N0, N0, HRS)],
            ["Run configuration", "%d ensemble members, %d steps per hour, &Delta;t = %s s, %d steps in %d h, cell size %s m (assumed: 120 km / %d), %.3e cell updates." % (MEM0, SPH0, DT0, STEPS0, HRS, DX0, N0, UPD0)]],
           [4.2 * cm, W - 4.2 * cm]), Spacer(1, 4),
       P("<b>Method.</b> The configuration was run %d times in the same session. The headline value is the <b>minimum</b> total wall time (the run least disturbed by other activity); "
         "mean and sample standard deviation are also given. Wall time is measured inside the program from the start of reading the files to the last output file written, so "
         "it includes reading the input. The program times each phase separately, which gives the profile in Section 3 without an external profiler." % nrun),
       P("<b>Assumptions the guide does not give</b> (the same as A7 to A9 in Step 1): cell size 120 km / N; emission per hour divided by 3600; temperature and humidity read but not used; "
         "all four edges zero-gradient; decay 2e-5 /s; members 1 and up add a small seeded wind shift while member 0 uses the dataset winds exactly; 3 &times; 3 district mask and "
         "population weights are our own. The performance results do not depend on the exact values of these constants, the physical results do.", small)]

rows = [["Run", "Read files", "Stencil", "Hourly stats", "Output", "Total (s)"]]
for i, r in enumerate(R, 1): rows.append([i, "%.4f" % r["read"], "%.4f" % r["sten"], "%.4f" % r["stats"], "%.4f" % r["io"], "%.4f" % r["tot"]])
d_ += [P("2. Results on the instructor dataset", h1), tbl(rows, [2.0 * cm, 2.8 * cm, 2.8 * cm, 2.8 * cm, 2.8 * cm, W - 13.2 * cm]), Spacer(1, 3),
       tbl([["Statistic of the total time", "Value"], ["Minimum (headline)", "%.4f s" % TOT[0]], ["Mean", "%.4f s" % TOT[1]], ["Sample std dev", "%.4f s" % TOT[2]],
            ["Maximum", "%.4f s (%.2f&times; the minimum)" % (TOT[3], TOT[3] / TOT[0])], ["Best stencil rate", "%.0f million cell updates per second" % (R64 / 1e6)]], [5.5 * cm, 6 * cm]),
       Spacer(1, 3), fig_runs(), P("Figure 1. Total wall time of each repetition.", cap),
       P("<b>Run-to-run variation.</b> Run 1 was the slowest (%.3f s), which is typical of a first run after compiling (cold cache). The other four runs lie within %.0f%% of each other, "
         "so the measurement is repeatable for this size. The minimum is used as the headline value and the spread as the measurement uncertainty in later comparisons. "
         "Earlier runs of the larger development grids on this laptop varied by up to 1.7&times; before the laptop was put on mains power and in best-performance mode, so Phases 2 and 3 "
         "will time the baseline and the parallel versions alternately in the same session." % (R[0]["tot"], 100 * (max(r["tot"] for r in R[1:]) / min(r["tot"] for r in R[1:]) - 1)), base)]

pr = parts_of(best)
parx = {"read": "Not as written: text lines have variable length. Parallel only after converting to a binary file or splitting by member", "sten": "Yes: all cells independent within a step",
        "stats": "Yes: reductions after a barrier", "io": "Mostly no (sequential file output)", "rest": "Partly (tiny)"}
prof = [["Phase", "Seconds", "Share", "Parallelizable?"]]
for key, name, _ in PHASES: prof.append([name, "%.4f" % pr[key], "%.1f%%" % (100 * pr[key] / best["tot"]), parx[key]])
prof.append(["Total (fastest run)", "%.4f" % best["tot"], "100%", ""])
fs = pr["sten"] / best["tot"]; fr = pr["read"] / best["tot"]
amd_c = 1 / (1 - fs); amd_o = 1 / ((pr["read"] + pr["io"] + pr["rest"]) / best["tot"])
d_ += [P("3. Profile: where the time goes", h1), fig_breakdown(), P("Figure 2. Share of the total time per phase (fastest run).", cap), tbl(prof, [3.8 * cm, 2.0 * cm, 1.8 * cm, W - 7.6 * cm]), Spacer(1, 3),
       P("<b>Findings.</b>"),
       B("<b>Reading the two CSV files takes %.0f%% of the whole run</b> (%.2f s for %s rows, about %.1f &micro;s per row on this laptop), more than the stencil itself (%.0f%%). "
         "This is specific to the instructor's file format and to the small grid: the file holds one row per cell per hour, so reading grows with N&sup2; while the stencil work grows faster (more cells <i>and</i> more time steps)." % (100 * fr, pr["read"], "{:,}".format(ROWS0), C_READ * 1e6, 100 * fs)),
       B("The stencil update (<i>stencil_step</i>) remains the part to parallelize, at %.0f%% of the time and about %.1f ns per cell update." % (100 * fs, 1e9 / R64)),
       B("If only the stencil is parallelized, Amdahl's law (Section 6) limits the speed-up on this dataset to <b>%.2f&times;</b>, however many cores are used. "
         "Reading the input and writing the output must be made cheaper or parallel as well." % amd_c)]

# 4 larger grids / model
sc = [["Development scene", "Grid", "Members", "Cell updates", "Min total", "Best stencil rate (M updates/s)"]]
for t in ("S", "M", "L"):
    if t in dev: d = dev[t]; sc.append([t, "%d &times; %d" % (d["n"], d["n"]), d["members"], "%.2e" % d["U"], fmt_t(d["tot"]), "%.0f" % (d["R"] / 1e6)])
pL = dev["L"]["U"] / dev["M"]["R"] + dev["L"]["members"] * 48 * dev["L"]["n"] ** 2 * CS_DEV
d_ += [P("4. Scaling to larger grids", h1),
       P("Only the 64 &times; 64 dataset has been timed on the group laptop so far. To judge how the stencil behaves on much larger grids we use the earlier runs of the <b>same "
         "stencil code</b> on our own development scene (invented formula inputs, grids of 120, 480 and 1,200 cells). They do not describe the instructor's data, but the stencil kernel "
         "and its memory access pattern are identical.", small), Spacer(1, 3),
       tbl(sc, [3.4 * cm, 2.6 * cm, 1.9 * cm, 2.6 * cm, 2.2 * cm, W - 12.7 * cm]), Spacer(1, 3),
       P("The stencil rate stays between %.0f and %.0f million updates per second from a 64 &times; 64 grid up to 1,200 &times; 1,200 (58 MB, far beyond cache), so no slowdown from leaving "
         "the cache is visible. As a check, the rate measured at tier M predicts the tier-L time to %+.0f%% (predicted %s, measured %s). For the predictions below we use the "
         "<b>tier-L rate (%.0f M updates/s)</b>, the one measured on the largest grid." % (min(R64, RL, dev["M"]["R"]) / 1e6, max(R64, RL, dev["M"]["R"]) / 1e6,
                                                                              100 * (pL - dev["L"]["tot"]) / dev["L"]["tot"], fmt_t(pL), fmt_t(dev["L"]["tot"]), RL / 1e6), base)]

mrows = [["Dataset size", "Mem-bers", "Steps (48 h)", "Stencil", "Read CSV", "Stats", "Predicted total", "Meets 54 min?", "Speed-up needed"]]
for N in (64, 256, 512, 1024):
    for m in (16, 32):
        tot, st, rd, sx = model(N, m, RL, True); sph, steps = steps_for(N)
        mrows.append(["%d &times; %d" % (N, N), m, "{:,}".format(steps), fmt_t(st), fmt_t(rd), fmt_t(sx), "<b>%s</b>" % fmt_t(tot), "yes" if tot <= TARGET else "no", "%.2f&times;" % max(1.0, tot / TARGET)])
d_ += [P("5. Performance model and predictions", h1),
       P("<b>Model.</b> Serial run time = stencil work / rate + reading the files + hourly statistics + output and setup:"),
       P("T = members &times; N&sup2; &times; steps / R &nbsp;+&nbsp; N&sup2; &times; 48 &times; c<sub>r</sub> &nbsp;+&nbsp; members &times; N&sup2; &times; 48 &times; c<sub>s</sub> &nbsp;+&nbsp; T<sub>out</sub>",
         ParagraphStyle("eq", parent=base, alignment=1, fontSize=10, leading=15)),
       P("R = %.0f M updates/s (tier L); c<sub>r</sub> = %.2f &micro;s per CSV row; c<sub>s</sub> = %.1f ns per cell per hourly scan; T<sub>out</sub> + setup = %.2f s (all measured above, c<sub>r</sub>, c<sub>s</sub> and "
         "T<sub>out</sub> at 64 &times; 64). Steps come from the stability limit with the largest wind in the file (3.4 and 1.8 m/s) plus the 0.75 m/s ensemble shift (Step 1, Section 1.2)." % (RL / 1e6, C_READ * 1e6, C_STATS * 1e9, T_OUT + T_REST), small),
       Spacer(1, 3), tbl(mrows, [2.2 * cm, 1.7 * cm, 1.7 * cm, 1.6 * cm, 1.6 * cm, 1.4 * cm, 2.0 * cm, 1.8 * cm, W - 14.0 * cm]),
       P("Table: predicted serial run times on this laptop (single thread). Only the 64 &times; 64 row has been measured (%.3f s, model for 16 members: %s). The other rows are extrapolations; "
         "reading is assumed to scale linearly with the number of rows, and at 1,024 &times; 1,024 the forcing arrays need about 1.2 GB of memory, which fits in the %s of this laptop." % (
             TOT[0], "%.3f s" % model(64, 16, RL), hw["RAM"]), cap)]
m1024 = model(1024, 16, RL)
d_ += [B("The model reproduces the measured 64 &times; 64 time to %+.0f%% (it uses the tier-L rate, which is slightly lower than the rate measured at 64 &times; 64)." % (100 * (model(64, 16, RL) - TOT[0]) / TOT[0])),
       B("With the instructor's dataset sizes the serial program already fits the 54-minute target for up to 512 &times; 512 with 32 members; at 1,024 &times; 1,024 it needs %s with 16 members "
         "and %s with 32. Parallelism is therefore needed for the largest sizes and for safety margin, not for the small ones." % (fmt_t(m1024), fmt_t(model(1024, 32, RL)))),
       B("The brief's own tiers are much larger: using the same rate, tier XL (2,400 &times; 2,400, 38,400 steps) with 16 members needs about %s serially, i.e. a speed-up of about %.0f&times; to reach 54 minutes, "
         "and with 32 members about %s (%.0f&times;). The brief itself says these cannot all be met on one laptop." % (
             fmt_t(16 * 2400 ** 2 * 38400 / RL), 16 * 2400 ** 2 * 38400 / RL / TARGET, fmt_t(32 * 2400 ** 2 * 38400 / RL), 32 * 2400 ** 2 * 38400 / RL / TARGET))]

arow = [["Processors P"]]; cols = [(64, "64 &times; 64 (measured)")] + [(N, "%d &times; %d (model)" % (N, N)) for N in (256, 512, 1024)]
fvals = []
for N, name in cols:
    if N == 64: f = 1 - fs
    else:
        tot, st, rd, sx = model(N, 16, RL, True); f = (rd + T_OUT + T_REST) / tot if False else 1 - st / tot
    fvals.append((name, f))
arow = [["Processors P"] + ["%s<br/>f = %.1f%%" % (n, 100 * f) for n, f in fvals]]
amd = lambda f, p: 1.0 / (f + (1 - f) / p) if p != float("inf") else 1.0 / f
for p_ in (2, 4, 8, 16, 64, float("inf")): arow.append(["&infin; (upper bound)" if p_ == float("inf") else str(p_)] + ["%.1f&times;" % amd(f, p_) for _, f in fvals])
f_opt = [(pr["read"] + pr["io"] + pr["rest"]) / best["tot"]] + [(model(N, 16, RL, True)[2] + T_OUT + T_REST) / model(N, 16, RL) for N in (256, 512, 1024)]
d_ += [P("6. Amdahl bound", h1),
       P("Amdahl's law limits the speed-up on P processors to 1 / (f + (1 &minus; f)/P), where <i>f</i> is the part of the run that is not parallelized. We use the <b>conservative</b> definition: "
         "everything except the stencil update counts as serial (reading, statistics, output, setup), with 16 members."),
       Spacer(1, 3), tbl(arow, [3.2 * cm] + [(W - 3.2 * cm) / 4] * 4), P("Table: Amdahl speed-up bound with only the stencil parallelized.", cap),
       B("On the 64 &times; 64 dataset the bound is only %.2f&times;. If the statistics are also parallelized (reductions) it rises to %.2f&times;; the CSV reading and the output then decide everything." % (amd_c, amd_o)),
       B("As the grid grows the stencil dominates and the bound rises: %.1f&times; at 256 &times; 256 (still below what a 4-core laptop could give), %.1f&times; at 512 &times; 512 and %.1f&times; at 1,024 &times; 1,024. "
         "Only at the largest size is the bound clearly above the 4 physical (8 logical) cores of this laptop, so there the hardware, not Amdahl's law, is the limit." % (1 / fvals[1][1], 1 / fvals[2][1], 1 / fvals[3][1])),
       B("Optimistic bound (only reading, output and setup serial): %s." % ", ".join("%s: %.0f&times;" % (n.split(" (")[0], 1 / f) for (n, _), f in zip(fvals, f_opt)))]

d_ += [P("7. Correctness evidence for the baseline", h1),
       B("Final field of member 0 after 48 h: sum = %s, L2 norm = %s, min = %s, max = %s &micro;g/m&sup3;." % summ),
       B("These match our own run in the workspace and an independent NumPy implementation of the same scheme to the digits printed (largest difference 7e-15 on 64 &times; 64)."),
       B("All %d runs on this laptop gave the same checksum (%s). It differs from the checksum on another machine; we believe this comes from compiler and floating-point rounding, but did not measure the size of the difference, "
         "so later phases will compare by tolerance (A4 in Step 1), not by exact hash." % (nrun, ", ".join(hashes))),
       B("Physical self-tests (mass conservation, diffusion against the analytic Gaussian, upwind transport, non-negativity, determinism): %d of %d passed on this laptop." % (n_pass, n_pass + n_fail))]

d_ += [P("8. Consequences for Phases 2 and 3 and limitations", h1),
       B("<b>Parallelize the stencil first</b>, then the statistics. <b>Input must be handled too:</b> convert the CSV files once to a binary file (or read them once and share the arrays), otherwise "
         "the serial reading will cap the speed-up at small and medium grids."),
       B("<b>OpenMP expectation.</b> The measured rate (%.0f M updates/s) corresponds to roughly %.0f&ndash;%.0f GB/s of memory traffic on one core, a small part of what a laptop memory system can supply. "
         "We therefore expect scaling to continue to about the 4 physical cores; this is a hypothesis for Phase 2." % (RL / 1e6, 40 * RL / 1e9, 50 * RL / 1e9)),
       B("<b>Ensemble parallelism</b> needs every worker to hold the whole forcing data (1.2 GB at 1,024 &times; 1,024), so memory limits the number of processes."),
       Spacer(1, 4),
       P("<b>Limitations.</b> (1) Only the 64 &times; 64 instructor dataset was timed on the laptop; larger sizes are predicted, with the stencil rate taken from the development scene. "
         "(2) The reading cost per row is measured at 64 &times; 64 only and assumed linear. (3) The dataset is synthetic, and cell size, boundary conditions, thresholds, districts and decay are our assumptions "
         "until the instructor specifies them. (4) With this data the largest concentration in a one-member check was 133 &micro;g/m&sup3;, below the example threshold of 150 &micro;g/m&sup3;, so the exceedance "
         "maps are expected to be all zero; this was not checked for all 16 members. (5) One laptop; its speed is not constant. (6) Memory traffic is estimated, not measured.", base)]

def footer(c, doc):
    c.saveState(); c.setFont("DV", 8); c.setFillColor(colors.HexColor("#555555"))
    c.drawString(2 * cm, 1.2 * cm, "CC425 SmogCast - Phase 1 - Baseline Characterization")
    c.drawRightString(A4[0] - 2 * cm, 1.2 * cm, "Page %d" % doc.page); c.restoreState()
doc = SimpleDocTemplate(OUT, pagesize=A4, leftMargin=2 * cm, rightMargin=2 * cm, topMargin=1.8 * cm, bottomMargin=2 * cm, title="CC425 SmogCast - Baseline Characterization", author="Group")
doc.build(d_, onFirstPage=footer, onLaterPages=footer)
print("ok", OUT)
