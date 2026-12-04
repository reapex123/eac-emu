#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>

#define IOCTL_BASE   CTL_CODE(0x8000, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_READ   CTL_CODE(0x8000, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define VN_MAGIC 0x564E5244

#pragma pack(push, 8)
struct BASE_REQ { ULONG Pid; ULONG Pad; WCHAR Name[64]; ULONGLONG Out; ULONG Count; ULONG Found; ULONG Magic; ULONG Ver; ULONG Del; ULONG Pad3; };
struct READ_REQ { ULONG Pid; ULONG Pad; ULONGLONG Addr; ULONGLONG Buf; ULONG Size; ULONG Pad2; };
#pragma pack(pop)

#define O_GENGINE 0x1C14F058ULL
#define O_VIEWPORT 0xB70
#define O_WORLD 0x78
#define O_GINST 0x248
#define O_LPARR 0x38
#define O_PCLINK 0x30
#define O_PAWNLINK 0x320
#define O_MESHLINK 0x2F8
#define O_OUTER 0x18
#define O_ACTORS 0x208

static HANDLE g_dev = INVALID_HANDLE_VALUE;
static DWORD g_pid = 0;

static BOOL Plausible(uint64_t p) { return p >= 0x10000 && p < 0x7FFFFFFFFFFFULL && (p & 3) == 0; }
static BOOL PlausibleP(uint64_t p) { return p >= 0x10000 && p < 0x7FFFFFFFFFFFULL && (p & 7) == 0; }
static int Heap(uint64_t p) { return p >= 0x0000000100000000ULL && p < 0x0000800000000000ULL; }

static BOOL Rd(uint64_t a, void *b, ULONG n)
{
    READ_REQ r; DWORD ret = 0;
    if (!Plausible(a)) return FALSE;
    memset(&r, 0, sizeof(r));
    r.Pid = g_pid; r.Addr = a; r.Buf = (ULONGLONG)(ULONG_PTR)b; r.Size = n;
    return DeviceIoControl(g_dev, IOCTL_READ, &r, sizeof(r), &r, sizeof(r), &ret, NULL) != 0;
}
static uint64_t Rd64(uint64_t a) { uint64_t v = 0; if (!Rd(a, &v, 8)) return 0; return v; }

static HANDLE FindDev(DWORD pid)
{
    char path[160], suf[8]; int i, k;
    for (i = 0; i < 16; i++)
    {
        if (i == 0) suf[0] = 0; else sprintf_s(suf, "%d", i);
        for (k = 0; k < 2; k++)
        {
            if (k == 0) sprintf_s(path, "\\\\.\\vnreader%s", suf);
            else sprintf_s(path, "\\\\.\\GLOBALROOT\\Device\\vnreader%s", suf);
            HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) continue;
            BASE_REQ br; DWORD ret = 0;
            memset(&br, 0, sizeof(br)); br.Pid = pid;
            if (DeviceIoControl(h, IOCTL_BASE, &br, sizeof(br), &br, sizeof(br), &ret, NULL) && br.Magic == VN_MAGIC)
                return h;
            CloseHandle(h);
        }
    }
    return INVALID_HANDLE_VALUE;
}

static uint64_t GetBase(DWORD pid)
{
    BASE_REQ br; DWORD ret = 0;
    memset(&br, 0, sizeof(br)); br.Pid = pid; br.Name[0] = 0;
    if (!DeviceIoControl(g_dev, IOCTL_BASE, &br, sizeof(br), &br, sizeof(br), &ret, NULL)) return 0;
    return br.Out;
}

int main(int argc, char **argv)
{
    if (argc < 2) return 1;
    g_pid = (DWORD)strtoul(argv[1], NULL, 10);
    g_dev = FindDev(g_pid);
    if (g_dev == INVALID_HANDLE_VALUE) { printf("no device\n"); return 1; }

    uint64_t base = GetBase(g_pid);
    if (!base) return 1;

    uint64_t e = Rd64(base + O_GENGINE);
    uint64_t vp = Plausible(e) ? Rd64(e + O_VIEWPORT) : 0;
    uint64_t w = Plausible(vp) ? Rd64(vp + O_WORLD) : 0;
    uint64_t gi = Plausible(w) ? Rd64(w + O_GINST) : 0;
    uint64_t lpa = Plausible(gi) ? Rd64(gi + O_LPARR) : 0;
    uint64_t lp = PlausibleP(lpa) ? Rd64(lpa) : 0;
    uint64_t pc = PlausibleP(lp) ? Rd64(lp + O_PCLINK) : 0;
    uint64_t self = PlausibleP(pc) ? Rd64(pc + O_PAWNLINK) : 0;
    if (!PlausibleP(self)) return 1;

    uint64_t lvl = Rd64(self + O_OUTER);
    uint64_t actors = PlausibleP(lvl) ? Rd64(lvl + O_ACTORS) : 0;
    if (!PlausibleP(actors)) return 1;

    for (int k = 0; k < 400; k++)
    {
        uint64_t el = Rd64(actors + (uint64_t)k * 8);
        uint64_t mesh;
        double q[4], pos[3], mag;

        if (!PlausibleP(el) || !Heap(el) || el == self) continue;
        mesh = Rd64(el + O_MESHLINK);
        if (!PlausibleP(mesh) || !Heap(mesh)) continue;
        if (!Rd(mesh + 0x1E0, q, 32)) continue;
        mag = sqrt(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
        if (!(mag > 0.95 && mag < 1.05)) continue;
        if (!Rd(mesh + 0x200, pos, 24)) continue;
        if (fabs(pos[0]) + fabs(pos[1]) + fabs(pos[2]) < 100.0) continue;

        printf("actor[%d] el=%llx mesh=%llx pos %.1f %.1f %.1f\n", k,
               (unsigned long long)el, (unsigned long long)mesh, pos[0], pos[1], pos[2]);

        for (int off = 0x1C0; off < 0x260; off += 8)
        {
            double d[3] = { 0 };
            if (!Rd(mesh + off, d, 24)) continue;
            printf("  +%03x  %10.3f %10.3f %10.3f\n", off, d[0], d[1], d[2]);
        }
        return 0;
    }
    printf("none\n");
    return 0;
}