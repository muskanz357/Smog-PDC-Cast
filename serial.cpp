// =====================================================================
//  CC425 SmogCast - Phase 1 - Serial baseline (reference implementation)
//
//  Forecasts PM2.5 over a 120 km x 120 km region around Lahore for 48 h.
//  Model : 2D advection-diffusion-decay-emission, 5-point stencil,
//          first-order upwind advection, explicit time stepping.
//
//      C(n+1)[i,j] = C(n)[i,j] + dt * [ K*(C[i+1,j]+C[i-1,j]+C[i,j+1]+C[i,j-1]-4C[i,j])/dx^2
//                                       - A[i,j] - lambda*C[i,j] + S[i,j] ]
//
//  IMPORTANT - INPUT DATA STATUS
//  The instructor's synthetic generator / file format has NOT been announced
//  yet. Until it is, this program builds its own small DEVELOPMENT inputs
//  (emissions, winds, population, districts) from simple formulas defined
//  in physical coordinates. All development assumptions are marked "DEV".
//  When the real files are released, replace the function build_inputs()
//  and keep everything else unchanged.
//
//  Build : g++ -O2 -std=c++14 -ffp-contract=off serial.cpp -o serial
//  Run   : ./serial --tier S --members 4 --out out_S
//          ./serial --selftest
// =====================================================================
// portability for older MinGW/Windows compilers (must come before the other includes)
#ifdef _WIN32
#define _USE_MATH_DEFINES
#define __USE_MINGW_ANSI_STDIO 1
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <direct.h>
#else
#include <sys/stat.h>
#endif
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <queue>
#include <string>
#include <vector>

using std::vector;
// Wall-clock timer. Old MinGW builds of std::chrono::steady_clock tick only every
// ~1-16 ms, which makes the per-phase times noisy; on Windows we use the
// high-resolution performance counter instead (time is returned in seconds).
struct Clock {
    typedef double time_point;
    static time_point now() {
#ifdef _WIN32
        static double inv = 0.0;
        if (inv == 0.0) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); inv = 1.0 / (double)f.QuadPart; }
        LARGE_INTEGER c; QueryPerformanceCounter(&c);
        return (double)c.QuadPart * inv;
#else
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
    }
};
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
static void make_dir(const std::string &p) {   // one level only; fine if it already exists
#ifdef _WIN32
    _mkdir(p.c_str());
#else
    mkdir(p.c_str(), 0755);
#endif
}
static double secs(Clock::time_point a, Clock::time_point b) { return b - a; }

// ----------------------------- model constants -----------------------
static const double DOMAIN_M = 120000.0;  // 120 km
static const double K_DIFF   = 50.0;      // m^2/s (given in the brief)
static const double UV_MAX   = 3.0;       // |u|,|v| <= 3 m/s (given)
static double LAMBDA         = 2.0e-5;    // 1/s  DEV: not given; half-life ~9.6 h
static const double C_INIT   = 40.0;      // ug/m3 DEV: uniform initial field
static const int    N_DIST   = 9;         // 3x3 districts (mask is DEV)
static const int    TOPK     = 20;
static const double THR[2]   = {150.0, 250.0};  // example thresholds from the brief

struct Cfg {
    int    N = 120;
    double dx = 1000.0;
    int    hours = 48;
    int    members = 1;
    uint64_t seed = 12345;
    double tol = 1e-6;   // "borderline" band around a threshold (ug/m3)
    std::string out = "out";
    bool quiet = false;
    bool writeOutput = true;
    std::string data;          // folder with the instructor's CSV files ("" = built-in DEV scene)
    double domainKm = 120.0;   // physical domain size, used only with --data (dx = domain / N)
};

// stable time step: dt <= 0.9 / ((|u|max+|v|max)/dx + 4K/dx^2), rounded down so
// that an integer number of steps fills one hour
static void time_step(double dx, int &stepsPerHour, double &dt, double umax = UV_MAX, double vmax = UV_MAX) {
    double dtmax = 0.9 / ((umax + vmax) / dx + 4.0 * K_DIFF / (dx * dx));
    stepsPerHour = (int)std::ceil(3600.0 / dtmax);
    dt = 3600.0 / stepsPerHour;
}

// ----------------------------- deterministic RNG ---------------------
// Own generator so results are identical on every compiler/OS.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 6364136223846793005ULL + 1442695040888963407ULL) {}
    uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    double uni() { return (next() >> 11) * (1.0 / 9007199254740992.0); }  // [0,1)
    double sym() { return 2.0 * uni() - 1.0; }                              // [-1,1)
};

// ----------------------------- inputs (DEV) --------------------------
struct Inputs {
    int N; double dx;
    vector<double> S;       // emission, ug/m3/s per cell, N*N
    vector<double> pop;     // population weight, N*N
    vector<uint8_t> dist;   // district id 0..8, N*N
    vector<double> patU, patV;  // smooth spatial wind patterns, N*N
    vector<double> band;    // crop-burning profile along east boundary, N
};

static double gauss(double d2, double s) { return std::exp(-d2 / (2.0 * s * s)); }

static void build_inputs(const Cfg &c, Inputs &in) {  // <-- replace with instructor data
    int N = c.N; double dx = c.dx;
    in.N = N; in.dx = dx;
    in.S.assign((size_t)N * N, 0.0); in.pop.assign((size_t)N * N, 0.0);
    in.dist.assign((size_t)N * N, 0); in.patU.assign((size_t)N * N, 0.0);
    in.patV.assign((size_t)N * N, 0.0); in.band.assign(N, 0.0);
    // all fields are functions of physical position (km), so every tier samples the same scene
    const double cx = 60, cy = 60;  // city centre in km
    for (int i = 0; i < N; i++) {
        double y = (i + 0.5) * dx / 1000.0;
        for (int j = 0; j < N; j++) {
            double x = (j + 0.5) * dx / 1000.0;
            size_t q = (size_t)i * N + j;
            double r2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            double s = 2.0e-4;                                  // background
            s += 4.0e-4 * gauss(r2, 12.0);                      // dense city traffic
            s += 3.0e-4 * gauss((y - 55) * (y - 55), 0.8) * gauss((x - 60) * (x - 60), 35.0);   // E-W highway
            s += 3.0e-4 * gauss((x - 62) * (x - 62), 0.8) * gauss((y - 60) * (y - 60), 35.0);   // N-S highway
            s += 1.5e-3 * gauss((x - 75) * (x - 75) + (y - 48) * (y - 48), 1.2);  // industrial cluster
            s += 1.2e-3 * gauss((x - 45) * (x - 45) + (y - 70) * (y - 70), 1.0);  // kiln cluster
            in.S[q] = s;
            in.pop[q] = 1.0 + 40.0 * gauss(r2, 10.0) + 6.0 * gauss(r2, 25.0);
            in.dist[q] = (uint8_t)((i * 3 / N) * 3 + (j * 3 / N));
            in.patU[q] = 0.6 * std::sin(2 * M_PI * y / 120.0) * std::cos(M_PI * x / 120.0);
            in.patV[q] = 0.5 * std::cos(2 * M_PI * x / 120.0) * std::sin(M_PI * y / 120.0);
        }
        double y2 = (i + 0.5) * dx / 1000.0;
        in.band[i] = gauss((y2 - 62) * (y2 - 62), 18.0);   // burning band centred north-east
    }
}

// east-boundary concentration (crop burning), time-varying: ug/m3 DEV
static double inflow_amp(double t_sec) {
    double h = t_sec / 3600.0;
    return 40.0 + 260.0 * (0.5 + 0.5 * std::sin(2 * M_PI * (h - 12.0) / 24.0));
}

// hourly wind: members differ by seeded perturbations (DEV)
struct WindHour { double u0, v0; };
static void member_winds(const Cfg &c, int m, vector<WindHour> &w) {
    Rng r(c.seed + 1000003ULL * (uint64_t)(m + 1));
    w.resize(c.hours);
    double pu = 0.0, pv = 0.0;
    for (int h = 0; h < c.hours; h++) {
        pu = 0.8 * pu + 0.35 * r.sym();   // temporally correlated perturbation
        pv = 0.8 * pv + 0.35 * r.sym();
        w[h].u0 = -1.2 + 0.8 * std::sin(2 * M_PI * h / 24.0) + pu;      // mostly blowing westward
        w[h].v0 =  0.3 * std::sin(2 * M_PI * h / 18.0) + pv;
    }
}

// ----------------------------- instructor dataset --------------------
// Files written by the instructor's generate_smogcast_dataset.py:
//   initial_conditions.csv : row,col,pm25_ug_m3
//   hourly_forcing.csv     : hour,row,col,emission_ug_m3_h,wind_u_m_s,wind_v_m_s,temperature_c,relative_humidity_pct
//   metadata.json          : rows, columns, simulation_hours, ...
// ASSUMPTIONS (the guide does not say): row -> i (north-south), col -> j (east-west) index;
// u = wind along +col, v = wind along +row; emission is per hour so we divide by 3600;
// temperature and humidity are read but NOT used by the model; domain = 120 km, so dx = 120 km / N.
struct Dataset {
    int N = 0, hours = 0;
    vector<double> init;      // N*N
    vector<double> S, U, V;   // hours*N*N   (S in ug/m3/s)
    double umax = 0, vmax = 0;
};

static bool json_int(const std::string &txt, const char *key, int &out) {
    size_t p = txt.find(std::string("\"") + key + "\""); if (p == std::string::npos) return false;
    p = txt.find(':', p); if (p == std::string::npos) return false;
    out = atoi(txt.c_str() + p + 1); return true;
}

static bool load_dataset(const std::string &dir, Dataset &d, std::string &err) {
    std::string sep = (dir.empty() || dir.back() == '/' || dir.back() == '\\') ? "" : "/";
    FILE *fm = fopen((dir + sep + "metadata.json").c_str(), "r");
    if (!fm) { err = "cannot open " + dir + sep + "metadata.json"; return false; }
    std::string txt; char buf[4096]; size_t k;
    while ((k = fread(buf, 1, sizeof buf, fm)) > 0) txt.append(buf, k);
    fclose(fm);
    int rows = 0, cols = 0, hrs = 0;
    if (!json_int(txt, "rows", rows) || !json_int(txt, "columns", cols) || !json_int(txt, "simulation_hours", hrs)) { err = "metadata.json: rows/columns/simulation_hours missing"; return false; }
    if (rows != cols) { err = "grid is not square (code assumes N x N)"; return false; }
    d.N = rows; d.hours = hrs; const size_t cells = (size_t)rows * cols;
    d.init.assign(cells, 0.0); d.S.assign(cells * hrs, 0.0); d.U.assign(cells * hrs, 0.0); d.V.assign(cells * hrs, 0.0);
    std::vector<char> seen(cells, 0);
    FILE *fi = fopen((dir + sep + "initial_conditions.csv").c_str(), "r");
    if (!fi) { err = "cannot open initial_conditions.csv"; return false; }
    std::vector<char> line(1 << 16);
    if (!fgets(line.data(), (int)line.size(), fi)) { err = "initial_conditions.csv is empty"; fclose(fi); return false; }   // header
    size_t cnt = 0;
    while (fgets(line.data(), (int)line.size(), fi)) {
        char *e; int i = (int)strtol(line.data(), &e, 10); int j = (int)strtol(e + 1, &e, 10); double v = strtod(e + 1, &e);
        if (i < 0 || i >= rows || j < 0 || j >= cols) { err = "initial_conditions.csv: index out of range"; fclose(fi); return false; }
        d.init[(size_t)i * cols + j] = v; seen[(size_t)i * cols + j] = 1; cnt++;
    }
    fclose(fi);
    if (cnt != cells) { err = "initial_conditions.csv: wrong number of rows"; return false; }
    FILE *ff = fopen((dir + sep + "hourly_forcing.csv").c_str(), "r");
    if (!ff) { err = "cannot open hourly_forcing.csv"; return false; }
    if (!fgets(line.data(), (int)line.size(), ff)) { err = "hourly_forcing.csv is empty"; fclose(ff); return false; }
    cnt = 0;
    while (fgets(line.data(), (int)line.size(), ff)) {
        char *e; int h = (int)strtol(line.data(), &e, 10); int i = (int)strtol(e + 1, &e, 10); int j = (int)strtol(e + 1, &e, 10);
        double em = strtod(e + 1, &e), u = strtod(e + 1, &e), v = strtod(e + 1, &e);   // temperature, humidity ignored
        if (h < 0 || h >= hrs || i < 0 || i >= rows || j < 0 || j >= cols) { err = "hourly_forcing.csv: index out of range"; fclose(ff); return false; }
        size_t q = (size_t)h * cells + (size_t)i * cols + j;
        d.S[q] = em / 3600.0; d.U[q] = u; d.V[q] = v; cnt++;
        if (std::fabs(u) > d.umax) d.umax = std::fabs(u);
        if (std::fabs(v) > d.vmax) d.vmax = std::fabs(v);
    }
    fclose(ff);
    if (cnt != cells * (size_t)hrs) { err = "hourly_forcing.csv: wrong number of rows"; return false; }
    return true;
}

// Ensemble perturbation in data mode: member 0 = the instructor's winds unchanged.
// Members m>0 add a seeded, temporally correlated, spatially uniform shift (|shift| <= PERT/(1-0.8)).
static const double PERT = 0.15;                 // m/s, DEV choice
static const double PERT_BOUND = PERT / 0.2;     // worst case of the AR(1) sum
static void member_pert(const Cfg &c, int m, vector<WindHour> &w) {
    w.assign(c.hours, WindHour{0.0, 0.0});
    if (m == 0) return;
    Rng r(c.seed + 1000003ULL * (uint64_t)(m + 1));
    double pu = 0.0, pv = 0.0;
    for (int h = 0; h < c.hours; h++) { pu = 0.8 * pu + PERT * r.sym(); pv = 0.8 * pv + PERT * r.sym(); w[h].u0 = pu; w[h].v0 = pv; }
}
static inline double clampuv(double a) { return a > UV_MAX ? UV_MAX : (a < -UV_MAX ? -UV_MAX : a); }

// ----------------------------- the stencil kernel --------------------
// Fields are padded by one ghost cell on every side: stride = N+2.
// Reads Cc (current_grid), writes Cn (next_grid). Never in place.
static void stencil_step(const double *Cc, double *Cn, const double *U, const double *V, const double *S,
                         int N, double dx, double dt, double K, double lam) {
    const int st = N + 2;
    const double invdx = 1.0 / dx, kdx2 = K / (dx * dx);
    for (int i = 0; i < N; i++) {
        const double *row = Cc + (size_t)(i + 1) * st + 1;
        double *out = Cn + (size_t)(i + 1) * st + 1;
        const double *u = U + (size_t)i * N, *v = V + (size_t)i * N, *s = S + (size_t)i * N;
        for (int j = 0; j < N; j++) {
            double c = row[j];
            double w = row[j - 1], e = row[j + 1], so = row[j - st], no = row[j + st];
            double lap = e + w + no + so - 4.0 * c;
            double uu = u[j], vv = v[j];
            double adv = ((uu > 0 ? uu : 0.0) * (c - w) + (uu < 0 ? uu : 0.0) * (e - c) +
                          (vv > 0 ? vv : 0.0) * (c - so) + (vv < 0 ? vv : 0.0) * (no - c)) * invdx;
            out[j] = c + dt * (kdx2 * lap - adv - lam * c + s[j]);
        }
    }
}

// boundary ghost cells: west/north/south zero-gradient (outflow); east = inflow value
static void fill_ghosts(double *C, int N, const vector<double> &band, double amp) {
    const int st = N + 2;
    for (int i = 0; i < N; i++) {
        C[(size_t)(i + 1) * st + 0] = C[(size_t)(i + 1) * st + 1];
        C[(size_t)(i + 1) * st + N + 1] = amp * band[i];
    }
    for (int j = 0; j < N + 2; j++) {
        C[j] = C[st + j];
        C[(size_t)(N + 1) * st + j] = C[(size_t)N * st + j];
    }
}
static void fill_ghosts_zero_grad(double *C, int N) {
    const int st = N + 2;
    for (int i = 0; i < N; i++) {
        C[(size_t)(i + 1) * st] = C[(size_t)(i + 1) * st + 1];
        C[(size_t)(i + 1) * st + N + 1] = C[(size_t)(i + 1) * st + N];
    }
    for (int j = 0; j < N + 2; j++) { C[j] = C[st + j]; C[(size_t)(N + 1) * st + j] = C[(size_t)N * st + j]; }
}

// ----------------------------- hourly products -----------------------
struct Hot { double v; int i, j; };
struct HotCmp { bool operator()(const Hot &a, const Hot &b) const {  // min-heap by value, ties: larger index = "smaller"
    if (a.v != b.v) return a.v > b.v;
    if (a.i != b.i) return a.i < b.i;
    return a.j < b.j; } };

struct HourStats {
    double dmean[N_DIST], dmax[N_DIST];
    double exposure, cmax;
    long long n[2], nb[2];   // cells above each threshold, and cells within tol of it (borderline)
    Hot top[TOPK]; int ntop;
};

static void hourly_products(const double *C, const Inputs &in, const Cfg &c, HourStats &hs, vector<double> &blk, int r) {
    const int N = in.N, st = N + 2;
    double dsum[N_DIST] = {0}; long long dcnt[N_DIST] = {0};
    for (int d = 0; d < N_DIST; d++) { hs.dmax[d] = -1e300; }
    double wsum = 0, psum = 0, cmax = 0;
    long long n[2] = {0, 0}, nb[2] = {0, 0};
    std::priority_queue<Hot, vector<Hot>, HotCmp> heap;
    std::fill(blk.begin(), blk.end(), 0.0);
    const int B = N / r;
    for (int i = 0; i < N; i++) {
        const double *row = C + (size_t)(i + 1) * st + 1;
        for (int j = 0; j < N; j++) {
            double v = row[j]; size_t q = (size_t)i * N + j; int d = in.dist[q];
            dsum[d] += v; dcnt[d]++; if (v > hs.dmax[d]) hs.dmax[d] = v;
            wsum += in.pop[q] * v; psum += in.pop[q]; if (v > cmax) cmax = v;
            for (int t = 0; t < 2; t++) {
                if (v > THR[t]) n[t]++;
                if (std::fabs(v - THR[t]) < c.tol) nb[t]++;
            }
            blk[(size_t)(i / r) * B + (j / r)] += v;
            if ((int)heap.size() < TOPK) heap.push({v, i, j});
            else if (v > heap.top().v) { heap.pop(); heap.push({v, i, j}); }   // ties keep the earlier cell
        }
    }
    for (int d = 0; d < N_DIST; d++) hs.dmean[d] = dsum[d] / (double)dcnt[d];
    hs.exposure = wsum / psum; hs.cmax = cmax;
    for (int t = 0; t < 2; t++) { hs.n[t] = n[t]; hs.nb[t] = nb[t]; }
    hs.ntop = 0;
    vector<Hot> tmp; while (!heap.empty()) { tmp.push_back(heap.top()); heap.pop(); }
    std::sort(tmp.begin(), tmp.end(), [](const Hot &a, const Hot &b) {
        if (a.v != b.v) return a.v > b.v;
        if (a.i != b.i) return a.i < b.i;
        return a.j < b.j; });
    for (auto &h : tmp) hs.top[hs.ntop++] = h;
    double inv = 1.0 / (double)(r * r);
    for (auto &b : blk) b *= inv;   // block means
}

static uint64_t fnv1a(const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p; uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; } return h;
}

// ----------------------------- one full run --------------------------
struct RunResult {
    double t_read = 0, t_setup = 0, t_stencil = 0, t_bc = 0, t_stats = 0, t_io = 0, t_total = 0;
    int N = 0; double dx = 0; int hours = 0;
    long long updates = 0; int stepsPerHour = 0, steps = 0; double dt = 0;
    uint64_t hash0 = 0; double sum0 = 0, l2_0 = 0, min0 = 0, max0 = 0;
};

static RunResult run(const Cfg &c0) {
    RunResult R; auto T0 = Clock::now();
    Cfg c = c0; Dataset ds; const bool useData = !c.data.empty();
    if (useData) {
        std::string err;
        if (!load_dataset(c.data, ds, err)) { fprintf(stderr, "dataset error: %s\n", err.c_str()); exit(3); }
        if (c.hours > ds.hours) { fprintf(stderr, "dataset has only %d hours\n", ds.hours); exit(3); }
        c.N = ds.N; c.dx = c.domainKm * 1000.0 / ds.N;
        R.t_read = secs(T0, Clock::now());
    }
    Inputs in; build_inputs(c, in);   // in data mode: only the district mask and population weights are used (DEV)
    const int N = c.N, st = N + 2; const size_t padN = (size_t)st * st, cells = (size_t)N * N;
    R.N = N; R.dx = c.dx; R.hours = c.hours;
    if (useData) time_step(c.dx, R.stepsPerHour, R.dt, ds.umax + PERT_BOUND, ds.vmax + PERT_BOUND);
    else time_step(c.dx, R.stepsPerHour, R.dt);
    R.steps = R.stepsPerHour * c.hours;
    vector<double> A(padN), Bf(padN), U(cells), V(cells);
    int r = std::max(1, (int)std::lround(1000.0 / c.dx)); if (N % r) r = 1;
    const int Bk = N / r; vector<double> blk((size_t)Bk * Bk);
    // per-member, per-block peak (max over hours of the block mean), for 1 km exceedance maps
    vector<vector<int>> exceed(2, vector<int>((size_t)Bk * Bk, 0));
    FILE *fd = nullptr, *fs = nullptr, *fh = nullptr;
    if (c.writeOutput) {
        make_dir(c.out);
        fd = fopen((c.out + "/district_stats.csv").c_str(), "w");
        fs = fopen((c.out + "/hourly_summary.csv").c_str(), "w");
        fh = fopen((c.out + "/hotspots.csv").c_str(), "w");
        fprintf(fd, "member,hour,district,mean,max\n");
        fprintf(fs, "member,hour,pop_weighted_exposure,max_conc,n_gt150,n_gt250,borderline150,borderline250\n");
        fprintf(fh, "member,hour,rank,row,col,value\n");
    }
    R.t_setup += secs(T0, Clock::now());
    for (int m = 0; m < c.members; m++) {
        auto t0 = Clock::now();
        vector<WindHour> wh; if (useData) member_pert(c, m, wh); else member_winds(c, m, wh);
        std::fill(A.begin(), A.end(), 0.0);
        for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) A[(size_t)(i + 1) * st + j + 1] = useData ? ds.init[(size_t)i * N + j] : C_INIT;
        vector<double> peak((size_t)Bk * Bk, 0.0);
        R.t_setup += secs(t0, Clock::now());
        double *Cc = A.data(), *Cn = Bf.data();
        for (int h = 0; h < c.hours; h++) {
            auto ta = Clock::now();
            const double *Sh = in.S.data();
            if (useData) {
                const size_t off = (size_t)h * cells; Sh = ds.S.data() + off;
                for (size_t q = 0; q < cells; q++) { U[q] = ds.U[off + q] + wh[h].u0; V[q] = ds.V[off + q] + wh[h].v0; }
            } else {
                for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) {
                    size_t q = (size_t)i * N + j;
                    U[q] = clampuv(wh[h].u0 + in.patU[q]); V[q] = clampuv(wh[h].v0 + in.patV[q]);
                }
            }
            R.t_setup += secs(ta, Clock::now());
            for (int s = 0; s < R.stepsPerHour; s++) {
                double t = ((double)h * R.stepsPerHour + s) * R.dt;
                auto tb = Clock::now();
                if (useData) fill_ghosts_zero_grad(Cc, N); else fill_ghosts(Cc, N, in.band, inflow_amp(t));
                auto tc = Clock::now();
                stencil_step(Cc, Cn, U.data(), V.data(), Sh, N, c.dx, R.dt, K_DIFF, LAMBDA);
                auto td = Clock::now();
                std::swap(Cc, Cn);                                  // swap after the whole step is done
                R.t_bc += secs(tb, tc); R.t_stencil += secs(tc, td);
            }
            R.updates += (long long)cells * R.stepsPerHour;
            auto te = Clock::now();
            HourStats hs; hourly_products(Cc, in, c, hs, blk, r);
            for (size_t b = 0; b < blk.size(); b++) if (blk[b] > peak[b]) peak[b] = blk[b];
            auto tf = Clock::now(); R.t_stats += secs(te, tf);
            if (c.writeOutput) {
                for (int d = 0; d < N_DIST; d++) fprintf(fd, "%d,%d,%d,%.10g,%.10g\n", m, h + 1, d, hs.dmean[d], hs.dmax[d]);
                fprintf(fs, "%d,%d,%.10g,%.10g,%.0f,%.0f,%.0f,%.0f\n", m, h + 1, hs.exposure, hs.cmax, (double)hs.n[0], (double)hs.n[1], (double)hs.nb[0], (double)hs.nb[1]);
                for (int k = 0; k < hs.ntop; k++) fprintf(fh, "%d,%d,%d,%d,%d,%.10g\n", m, h + 1, k + 1, hs.top[k].i, hs.top[k].j, hs.top[k].v);
            }
            R.t_io += secs(tf, Clock::now());
        }
        for (int t = 0; t < 2; t++) for (size_t b = 0; b < peak.size(); b++) if (peak[b] > THR[t]) exceed[t][b]++;
        if (m == 0) {   // checksum + summary of member 0's final field
            vector<double> f(cells); double s = 0, l2 = 0, mn = 1e300, mx = -1e300;
            for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) {
                double v = Cc[(size_t)(i + 1) * st + j + 1]; f[(size_t)i * N + j] = v; s += v; l2 += v * v;
                if (v < mn) mn = v;
                if (v > mx) mx = v; }
            R.hash0 = fnv1a(f.data(), cells * sizeof(double)); R.sum0 = s; R.l2_0 = std::sqrt(l2); R.min0 = mn; R.max0 = mx;
            if (c.writeOutput) {
                auto tw = Clock::now();
                FILE *fb = fopen((c.out + "/final_field_member0.bin").c_str(), "wb");
                fwrite(f.data(), sizeof(double), cells, fb); fclose(fb);
                R.t_io += secs(tw, Clock::now());
            }
        }
    }
    if (c.writeOutput) {
        auto tw = Clock::now();
        for (int t = 0; t < 2; t++) {
            FILE *fp = fopen((c.out + "/exceedance_prob_" + std::to_string((int)THR[t]) + "_1km.csv").c_str(), "w");
            for (int i = 0; i < Bk; i++) {
                for (int j = 0; j < Bk; j++)
                    fprintf(fp, "%s%.4f", j ? "," : "", (double)exceed[t][(size_t)i * Bk + j] / c.members);
                fprintf(fp, "\n");
            }
            fclose(fp);
        }
        fclose(fd); fclose(fs); fclose(fh);
        R.t_io += secs(tw, Clock::now());
    }
    R.t_total = secs(T0, Clock::now());
    return R;
}

// ----------------------------- self tests ----------------------------
static int g_fail = 0;
static void check(bool ok, const char *name, const char *detail) {
    printf("[%s] %s  %s\n", ok ? "PASS" : "FAIL", name, detail); if (!ok) g_fail++;
}

static int selftest() {
    char buf[200];
    // T0: step counts equal the course brief's work table
    { int sp; double dt; int N[4] = {120, 480, 1200, 2400}; double dx[4] = {1000, 250, 100, 50};
      long long want[4] = {1200, 5232, 15360, 38400}; bool ok = true;
      for (int k = 0; k < 4; k++) { time_step(dx[k], sp, dt); if ((long long)sp * 48 != want[k]) ok = false; (void)N; }
      check(ok, "T0 time steps per tier = 1200/5232/15360/38400", ""); }
    // T1: mass conservation (diffusion only, closed/zero-gradient walls)
    { int N = 64; double dx = 1000; int sp; double dt; time_step(dx, sp, dt);
      vector<double> A((size_t)(N + 2) * (N + 2), 0.0), B(A.size(), 0.0), U((size_t)N * N, 0.0), V(U), S(U);
      Rng r(7); double m0 = 0; for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double v = 100 * r.uni(); A[(size_t)(i + 1) * (N + 2) + j + 1] = v; m0 += v; }
      double *Cc = A.data(), *Cn = B.data();
      for (int s = 0; s < 400; s++) { fill_ghosts_zero_grad(Cc, N); stencil_step(Cc, Cn, U.data(), V.data(), S.data(), N, dx, dt, K_DIFF, 0.0); std::swap(Cc, Cn); }
      double m1 = 0; for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) m1 += Cc[(size_t)(i + 1) * (N + 2) + j + 1];
      double rel = std::fabs(m1 - m0) / m0; snprintf(buf, sizeof buf, "relative mass drift = %.2e (limit 1e-12)", rel);
      check(rel < 1e-12, "T1 mass conservation (no wind/decay/emission)", buf); }
    // T2: diffusion of a Gaussian vs the analytic solution
    { int N = 240; double dx = 100; int sp; double dt; time_step(dx, sp, dt);
      vector<double> A((size_t)(N + 2) * (N + 2), 0.0), B(A.size(), 0.0), U((size_t)N * N, 0.0), V(U), S(U);
      double s0 = 500.0, cx = N * dx / 2; double T = 3 * 3600.0; int steps = (int)std::round(T / dt);
      for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double x = (j + .5) * dx - cx, y = (i + .5) * dx - cx;
          A[(size_t)(i + 1) * (N + 2) + j + 1] = 100.0 * std::exp(-(x * x + y * y) / (2 * s0 * s0)); }
      double *Cc = A.data(), *Cn = B.data();
      for (int s = 0; s < steps; s++) { fill_ghosts_zero_grad(Cc, N); stencil_step(Cc, Cn, U.data(), V.data(), S.data(), N, dx, dt, K_DIFF, 0.0); std::swap(Cc, Cn); }
      double sig2 = s0 * s0 + 2 * K_DIFF * steps * dt; double want = 100.0 * s0 * s0 / sig2;
      double got = 0.25 * (Cc[(size_t)(N / 2) * (N + 2) + N / 2] + Cc[(size_t)(N / 2 + 1) * (N + 2) + N / 2] + Cc[(size_t)(N / 2) * (N + 2) + N / 2 + 1] + Cc[(size_t)(N / 2 + 1) * (N + 2) + N / 2 + 1]);
      double rel = std::fabs(got - want) / want; snprintf(buf, sizeof buf, "centre value %.4f vs analytic %.4f, rel error %.2e (limit 1e-2)", got, want, rel);
      check(rel < 1e-2, "T2 diffusion vs analytic Gaussian", buf); }
    // T3: pure advection moves the centre of mass by u*t
    { int N = 200; double dx = 100; double u = 2.0; double dt = 0.5 * dx / u; vector<double> A((size_t)(N + 2) * (N + 2), 0.0), B(A.size(), 0.0), U((size_t)N * N, u), V((size_t)N * N, 0.0), S((size_t)N * N, 0.0);
      for (int i = 90; i < 110; i++) for (int j = 40; j < 50; j++) A[(size_t)(i + 1) * (N + 2) + j + 1] = 1.0;
      auto com = [&](double *C) { double m = 0, mx = 0; for (int i = 0; i < N; i++) for (int j = 0; j < N; j++) { double v = C[(size_t)(i + 1) * (N + 2) + j + 1]; m += v; mx += v * (j + .5) * dx; } return mx / m; };
      double *Cc = A.data(), *Cn = B.data(); double x0 = com(Cc); int steps = 200;  // 10 km: stays inside the 20 km box
      for (int s = 0; s < steps; s++) { fill_ghosts_zero_grad(Cc, N); stencil_step(Cc, Cn, U.data(), V.data(), S.data(), N, dx, dt, 0.0, 0.0); std::swap(Cc, Cn); }
      double shift = com(Cc) - x0, want = u * dt * steps; double rel = std::fabs(shift - want) / want;
      snprintf(buf, sizeof buf, "shift %.3f m vs u*t = %.3f m, rel error %.2e (limit 1e-9)", shift, want, rel);
      check(rel < 1e-9, "T3 upwind advection transports mass at wind speed", buf); }
    // T4: non-negative and finite over a full tier-S run, determinism, outputs finite
    { Cfg c; c.N = 120; c.dx = 1000; c.hours = 48; c.members = 2; c.writeOutput = false; RunResult a = run(c), b = run(c);
      bool ok = std::isfinite(a.sum0) && a.min0 >= 0.0;
      snprintf(buf, sizeof buf, "min = %.4f, max = %.2f ug/m3", a.min0, a.max0); check(ok, "T4 tier S 48 h: finite and non-negative", buf);
      snprintf(buf, sizeof buf, "hash %08x%08x", (unsigned)(a.hash0 >> 32), (unsigned)(a.hash0 & 0xffffffffu)); check(a.hash0 == b.hash0, "T5 determinism: two runs give identical output", buf); }
    printf("\n%s (%d failed)\n", g_fail ? "SELF-TEST FAILED" : "ALL SELF-TESTS PASSED", g_fail);
    return g_fail ? 1 : 0;
}

// ----------------------------- main ----------------------------------
int main(int argc, char **argv) {
    Cfg c; std::string tier = "S"; bool st = false;
    for (int a = 1; a < argc; a++) {
        std::string s = argv[a]; auto nx = [&]() { return a + 1 < argc ? std::string(argv[++a]) : std::string(); };
        if (s == "--tier") tier = nx(); else if (s == "--members") c.members = atoi(nx().c_str());
        else if (s == "--hours") c.hours = atoi(nx().c_str()); else if (s == "--seed") c.seed = strtoull(nx().c_str(), 0, 10);
        else if (s == "--out") c.out = nx(); else if (s == "--lambda") LAMBDA = atof(nx().c_str());
        else if (s == "--tol") c.tol = atof(nx().c_str()); else if (s == "--no-output") c.writeOutput = false;
        else if (s == "--quiet") c.quiet = true; else if (s == "--selftest") st = true;
        else if (s == "--data") c.data = nx(); else if (s == "--domain-km") c.domainKm = atof(nx().c_str());
        else { fprintf(stderr, "unknown option %s\n", s.c_str()); return 2; }
    }
    if (st) return selftest();
    if (!c.data.empty()) { /* N and dx come from the dataset */ }
    else if (tier == "S") { c.N = 120; c.dx = 1000; } else if (tier == "M") { c.N = 480; c.dx = 250; }
    else if (tier == "L") { c.N = 1200; c.dx = 100; } else if (tier == "XL") { c.N = 2400; c.dx = 50; }
    else { fprintf(stderr, "tier must be S, M, L or XL\n"); return 2; }
    RunResult R = run(c);
    if (!c.data.empty())
        printf("SmogCast serial | dataset %s (%dx%d, dx=%.1f m) | %d members | %d h | steps/h=%d dt=%.3f s | total steps=%d\n",
               c.data.c_str(), R.N, R.N, R.dx, c.members, R.hours, R.stepsPerHour, R.dt, R.steps);
    else
        printf("SmogCast serial | tier %s (%dx%d, dx=%.0f m) | %d members | %d h | steps/h=%d dt=%.3f s | total steps=%d\n",
               tier.c_str(), c.N, c.N, c.dx, c.members, c.hours, R.stepsPerHour, R.dt, R.steps);
    printf("cell updates      : %.3e\n", (double)R.updates);
    printf("time read dataset : %.4f s\n", R.t_read);
    printf("time setup/input  : %.4f s\n", R.t_setup);
    printf("time boundary     : %.4f s\n", R.t_bc);
    printf("time stencil      : %.4f s\n", R.t_stencil);
    printf("time hourly stats : %.4f s\n", R.t_stats);
    printf("time output (I/O) : %.4f s\n", R.t_io);
    printf("TOTAL wall time   : %.4f s\n", R.t_total);
    printf("throughput        : %.2f Mupdates/s (stencil only)\n", R.updates / R.t_stencil / 1e6);
    printf("member0 final field: sum=%.10g  L2=%.10g  min=%.6g  max=%.6g  hash=%08x%08x\n", R.sum0, R.l2_0, R.min0, R.max0, (unsigned)(R.hash0 >> 32), (unsigned)(R.hash0 & 0xffffffffu));
    return 0;
}
