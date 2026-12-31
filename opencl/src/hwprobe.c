// EN: hwprobe.c - CPU-only hardware & runtime environment probe (see hwprobe.h).
// RU: hwprobe.c - CPU-проверка железа и окружения рантаймов (см. hwprobe.h).
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "json.h"
#include "sha512_simd.h"
#include "device.h"
#include "hwprobe.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <winreg.h>
#include <setupapi.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

const char *hwprobe_vendor_name(uint32_t vendor_id) {
    switch (vendor_id) {
    case 0x10DEu: return "nvidia";
    case 0x1002u: return "amd";
    case 0x8086u: return "intel";
    case 0x1414u: return "microsoft";
    default:      return "unknown";
    }
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int is_pci_delim(char c) {
    return c == '\0' || c == '\\' || c == '&';
}

static int ci_starts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (!*s || toupper((unsigned char)*s) != toupper((unsigned char)*prefix)) return 0;
        s++; prefix++;
    }
    return 1;
}

static int parse_hex4_token(const char *s, const char *tag, uint32_t *out) {
    size_t tl = strlen(tag);
    for (const char *p = s; *p; p++) {
        if (p != s && p[-1] != '\\' && p[-1] != '&') continue;
        if (!ci_starts_with(p, tag)) continue;
        uint32_t v = 0;
        int ok = 1;
        for (int k = 0; k < 4; k++) {
            int h = hex_digit(p[tl + k]);
            if (h < 0) { ok = 0; break; }
            v = (v << 4) | (uint32_t)h;
        }
        if (ok && is_pci_delim(p[tl + 4])) {
            *out = v;
            return 1;
        }
    }
    return 0;
}

int hwprobe_parse_win_pci_id(const char *dev_id, uint32_t *vendor_out, uint32_t *device_out) {
    if (!dev_id || !vendor_out || !device_out) return 0;
    if (!ci_starts_with(dev_id, "PCI\\")) return 0;
    uint32_t vid = 0, did = 0;
    if (!parse_hex4_token(dev_id + 4, "VEN_", &vid)) return 0;
    if (!parse_hex4_token(dev_id + 4, "DEV_", &did)) return 0;
    *vendor_out = vid;
    *device_out = did;
    return 1;
}

#ifdef _WIN32
static void wide_to_utf8(const WCHAR *w, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!w || !w[0]) return;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
    out[cap - 1] = 0;
}

static int ci_contains(const char *hay, const char *needle) {
    size_t nl = strlen(needle);
    if (!nl) return 1;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && toupper((unsigned char)p[i]) == toupper((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

static int extract_guid(const char *device_key, char *out, size_t cap) {
    const char *lb = strchr(device_key, '{');
    if (!lb) return 0;
    const char *rb = strchr(lb, '}');
    if (!rb || rb <= lb + 1) return 0;
    size_t n = (size_t)(rb - lb + 1);
    if (n >= cap) n = cap - 1;
    memcpy(out, lb, n);
    out[n] = 0;
    return 1;
}
#endif

#ifdef _WIN32
static int scan_pci_gpus_setupapi(HwPciGpu *out, int max) {
    // EN: Dynamically load setupapi.dll from System32 so headless/compute-only Windows GPUs
    // EN: without attached displays are still detected, with zero extra link dependencies.
    // RU: Динамически загружаем setupapi.dll из System32, чтобы видеть headless/compute-only
    // RU: видеокарты Windows без подключённого монитора, без новых зависимостей линковки.
    typedef HDEVINFO (WINAPI *pfn_GetClassDevsW)(const GUID *, PCWSTR, HWND, DWORD);
    typedef BOOL (WINAPI *pfn_EnumDeviceInfo)(HDEVINFO, DWORD, PSP_DEVINFO_DATA);
    typedef BOOL (WINAPI *pfn_GetDeviceInstanceIdW)(HDEVINFO, PSP_DEVINFO_DATA, PWSTR, DWORD, PDWORD);
    typedef BOOL (WINAPI *pfn_GetDeviceRegistryPropertyW)(HDEVINFO, PSP_DEVINFO_DATA, DWORD, PDWORD, PBYTE, DWORD, PDWORD);
    typedef BOOL (WINAPI *pfn_DestroyDeviceInfoList)(HDEVINFO);

    dynlib_t lib = dynlib_open("setupapi.dll");
    if (!lib) return 0;
    pfn_GetClassDevsW p_get = (pfn_GetClassDevsW)(uintptr_t)dynlib_sym(lib, "SetupDiGetClassDevsW");
    pfn_EnumDeviceInfo p_enum = (pfn_EnumDeviceInfo)(uintptr_t)dynlib_sym(lib, "SetupDiEnumDeviceInfo");
    pfn_GetDeviceInstanceIdW p_id =
        (pfn_GetDeviceInstanceIdW)(uintptr_t)dynlib_sym(lib, "SetupDiGetDeviceInstanceIdW");
    pfn_GetDeviceRegistryPropertyW p_prop =
        (pfn_GetDeviceRegistryPropertyW)(uintptr_t)dynlib_sym(lib, "SetupDiGetDeviceRegistryPropertyW");
    pfn_DestroyDeviceInfoList p_destroy =
        (pfn_DestroyDeviceInfoList)(uintptr_t)dynlib_sym(lib, "SetupDiDestroyDeviceInfoList");
    if (!p_get || !p_enum || !p_id || !p_prop || !p_destroy) {
        dynlib_close(lib);
        return 0;
    }

    // EN: Enumerate both Display and ComputeAccelerator device classes so headless TCC/compute
    // EN: GPUs on Windows are discovered alongside standard display adapters. For ComputeAccelerator
    // EN: entries, require a PCI\CC_03 display-controller compatible ID so Windows 11 NPUs
    // EN: (e.g. Intel AI Boost, PCI\CC_12) are not misclassified as GPUs.
    // RU: Перечисляем оба класса устройств — Display и ComputeAccelerator, чтобы headless
    // RU: TCC/вычислительные GPU в Windows обнаруживались наряду с обычными видеоадаптерами.
    // RU: Для ComputeAccelerator требуем PCI\CC_03, чтобы NPU (Intel AI Boost) не считались GPU.
    static const GUID kGuids[2] = {
        {0x4d36e968u, 0xe325u, 0x11ceu, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}}, // Display
        {0xf01a9d53u, 0x3ff6u, 0x48d2u, {0x9f, 0x97, 0xc8, 0xa7, 0x00, 0x4b, 0xe1, 0x0c}}, // ComputeAccelerator
    };

    if (max > HWPROBE_MAX_PCI_GPUS) max = HWPROBE_MAX_PCI_GPUS;
    char seen_inst[HWPROBE_MAX_PCI_GPUS][256];
    memset(seen_inst, 0, sizeof seen_inst);

    int n = 0;
    for (int gidx = 0; gidx < 2 && n < max; gidx++) {
        HDEVINFO hinfo = p_get(&kGuids[gidx], NULL, NULL, DIGCF_PRESENT);
        if (hinfo == INVALID_HANDLE_VALUE) continue;
        SP_DEVINFO_DATA did;
        for (DWORD i = 0; n < max; i++) {
            memset(&did, 0, sizeof did);
            did.cbSize = sizeof did;
            if (!p_enum(hinfo, i, &did)) break;
            WCHAR inst_w[256];
            memset(inst_w, 0, sizeof inst_w);
            if (!p_id(hinfo, &did, inst_w, (DWORD)(sizeof inst_w / sizeof inst_w[0]), NULL)) continue;
            inst_w[(sizeof inst_w / sizeof inst_w[0]) - 1] = 0;
            WCHAR desc_w[256];
            memset(desc_w, 0, sizeof desc_w);
            DWORD reg_type = 0;
            (void)p_prop(hinfo, &did, SPDRP_DEVICEDESC, &reg_type, (PBYTE)desc_w, (DWORD)sizeof desc_w, NULL);
            desc_w[(sizeof desc_w / sizeof desc_w[0]) - 1] = 0;

            char inst[256] = "", desc[256] = "";
            wide_to_utf8(inst_w, inst, sizeof inst);
            wide_to_utf8(desc_w, desc, sizeof desc);
            if (ci_contains(desc, "Microsoft Remote Display Adapter") ||
                ci_contains(desc, "RDPUDD")) continue;

            if (gidx == 1) {
                WCHAR comp_w[1024];
                memset(comp_w, 0, sizeof comp_w);
                DWORD comp_type = 0;
                int is_display_cc = 0;
                if (p_prop(hinfo, &did, SPDRP_COMPATIBLEIDS, &comp_type, (PBYTE)comp_w,
                           (DWORD)(sizeof comp_w - 2 * sizeof(WCHAR)), NULL)) {
                    for (const WCHAR *cp = comp_w; *cp; cp += wcslen(cp) + 1) {
                        char cid[128] = "";
                        wide_to_utf8(cp, cid, sizeof cid);
                        if (ci_contains(cid, "PCI\\CC_03")) {
                            is_display_cc = 1;
                            break;
                        }
                    }
                }
                if (!is_display_cc) continue;
            }

            int dup = 0;
            for (int k = 0; k < n; k++) {
                if (_stricmp(seen_inst[k], inst) == 0) { dup = 1; break; }
            }
            if (dup) continue;

            uint32_t vid = 0, dev_id = 0;
            int is_pci = hwprobe_parse_win_pci_id(inst, &vid, &dev_id);
            int is_basic = (vid == 0x1414u) || ci_contains(desc, "Microsoft Basic") ||
                           ci_contains(inst, "BASICDISPLAY");
            if (!is_pci && !is_basic) continue;

            snprintf(seen_inst[n], sizeof seen_inst[n], "%s", inst);
            HwPciGpu *g = &out[n++];
            memset(g, 0, sizeof *g);
            g->vendor_id = vid ? vid : (is_basic ? 0x1414u : 0u);
            g->device_id = dev_id;
            snprintf(g->vendor, sizeof g->vendor, "%s", hwprobe_vendor_name(g->vendor_id));
            snprintf(g->name, sizeof g->name, "%s", desc[0] ? desc : inst);
            snprintf(g->pci_slot, sizeof g->pci_slot, "%s", inst);
            g->is_basic_adapter = is_basic;
        }
        p_destroy(hinfo);
    }
    dynlib_close(lib);
    return n;
}
#endif

static int scan_pci_gpus(HwPciGpu *out, int max) {
    int n = 0;
#ifdef _WIN32
    n = scan_pci_gpus_setupapi(out, max);
    if (n > 0) return n;
    char seen_keys[HWPROBE_MAX_PCI_GPUS][128];
    memset(seen_keys, 0, sizeof seen_keys);
    DISPLAY_DEVICEW dd;
    for (DWORD i = 0; n < max; i++) {
        memset(&dd, 0, sizeof dd);
        dd.cb = sizeof dd;
        if (!EnumDisplayDevicesW(NULL, i, &dd, 0)) break;
        if (dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;

        char dev_name[128] = "", dev_str[256] = "", dev_id[256] = "", dev_key[256] = "";
        wide_to_utf8(dd.DeviceName, dev_name, sizeof dev_name);
        wide_to_utf8(dd.DeviceString, dev_str, sizeof dev_str);
        wide_to_utf8(dd.DeviceID, dev_id, sizeof dev_id);
        wide_to_utf8(dd.DeviceKey, dev_key, sizeof dev_key);

        if (ci_contains(dev_str, "Microsoft Remote Display Adapter") ||
            ci_contains(dev_str, "RDPUDD")) continue;

        // EN: Deduplicate multi-monitor outputs on the same GPU by the adapter {GUID} in
        // EN: DeviceKey, while keeping identical physical GPUs distinct.
        // RU: Дедуплицируем несколько мониторов одной GPU по {GUID} адаптера в DeviceKey,
        // RU: сохраняя две одинаковые физические видеокарты как отдельные записи.
        char dedup_key[128] = "";
        if (!extract_guid(dev_key, dedup_key, sizeof dedup_key))
            snprintf(dedup_key, sizeof dedup_key, "%s", dev_name[0] ? dev_name : dev_str);

        int dup = 0;
        for (int k = 0; k < n; k++) {
            if (strcmp(seen_keys[k], dedup_key) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        snprintf(seen_keys[n], sizeof seen_keys[n], "%s", dedup_key);
        HwPciGpu *g = &out[n++];
        memset(g, 0, sizeof *g);
        snprintf(g->name, sizeof g->name, "%s", dev_str);
        snprintf(g->pci_slot, sizeof g->pci_slot, "%s", dev_id);
        uint32_t vid = 0, did = 0;
        if (hwprobe_parse_win_pci_id(dev_id, &vid, &did)) {
            g->vendor_id = vid;
            g->device_id = did;
        }
        snprintf(g->vendor, sizeof g->vendor, "%s", hwprobe_vendor_name(g->vendor_id));
        if (g->vendor_id == 0x1414u || ci_contains(g->name, "Microsoft Basic"))
            g->is_basic_adapter = 1;
    }
#else
    DIR *dir = opendir("/sys/bus/pci/devices");
    if (!dir) return 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && n < max) {
        if (de->d_name[0] == '.') continue;
        char path[512], buf[64];
        snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/class", de->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        unsigned long cls = 0;
        int ok = fgets(buf, sizeof buf, f) != NULL && sscanf(buf, "%lx", &cls) == 1;
        fclose(f);
        if (!ok) continue;
        // Display controllers: VGA (0x0300), XGA (0x0301), 3D (0x0302), Other (0x0380).
        unsigned long base_cls = cls >> 8;
        if (base_cls != 0x0300ul && base_cls != 0x0301ul &&
            base_cls != 0x0302ul && base_cls != 0x0380ul) continue;
        unsigned long vid = 0, did = 0;
        snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/vendor", de->d_name);
        f = fopen(path, "r");
        if (f) {
            if (fgets(buf, sizeof buf, f)) (void)sscanf(buf, "%lx", &vid);
            fclose(f);
        }
        snprintf(path, sizeof path, "/sys/bus/pci/devices/%s/device", de->d_name);
        f = fopen(path, "r");
        if (f) {
            if (fgets(buf, sizeof buf, f)) (void)sscanf(buf, "%lx", &did);
            fclose(f);
        }
        HwPciGpu *g = &out[n++];
        memset(g, 0, sizeof *g);
        g->vendor_id = (uint32_t)vid;
        g->device_id = (uint32_t)did;
        snprintf(g->vendor, sizeof g->vendor, "%s", hwprobe_vendor_name(g->vendor_id));
        snprintf(g->pci_slot, sizeof g->pci_slot, "%s", de->d_name);
        snprintf(g->name, sizeof g->name, "%s PCI %04x:%04x",
                 g->vendor, (unsigned)g->vendor_id, (unsigned)g->device_id);
    }
    closedir(dir);
#endif
    return n;
}

#ifndef _WIN32
static int count_icd_path(const char *path) {
    if (!path || !path[0]) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    if (S_ISREG(st.st_mode)) {
        size_t l = strlen(path);
        return (l > 4 && strcmp(path + l - 4, ".icd") == 0 && access(path, R_OK) == 0) ? 1 : 0;
    }
    if (!S_ISDIR(st.st_mode)) return 0;
    DIR *dir = opendir(path);
    if (!dir) return 0;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        size_t l = strlen(de->d_name);
        if (l <= 4 || strcmp(de->d_name + l - 4, ".icd") != 0) continue;
        char full[1024];
        int fn = snprintf(full, sizeof full, "%s/%s", path, de->d_name);
        if (fn <= 0 || (size_t)fn >= sizeof full) continue;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, R_OK) == 0)
            count++;
    }
    closedir(dir);
    return count;
}
#endif

static int count_opencl_icds(void) {
    int count = 0;
#ifdef _WIN32
    HKEY hk = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Khronos\\OpenCL\\Vendors",
                      0, KEY_READ | KEY_WOW64_64KEY, &hk) == ERROR_SUCCESS) {
        char val_name[512];
        DWORD idx = 0;
        for (;;) {
            DWORD name_len = sizeof val_name;
            DWORD type = 0, data = 0, data_len = sizeof data;
            LONG rc = RegEnumValueA(hk, idx++, val_name, &name_len, NULL, &type, (LPBYTE)&data, &data_len);
            if (rc == ERROR_NO_MORE_ITEMS) break;
            if (rc == ERROR_SUCCESS && type == REG_DWORD && data == 0) count++;
        }
        RegCloseKey(hk);
    }
    // EN: Modern DCH display and compute-accelerator drivers register 64-bit OpenCL ICDs via OpenCLDriverName.
    // RU: Современные DCH-драйверы видеокарт и ускорителей регистрируют 64-битные OpenCL ICD через OpenCLDriverName.
    static const char *const kClsKeys[2] = {
        "SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}",
        "SYSTEM\\CurrentControlSet\\Control\\Class\\{f01a9d53-3ff6-48d2-9f97-c8a7004be10c}",
    };
    for (int ci = 0; ci < 2; ci++) {
        HKEY cls = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, kClsKeys[ci],
                          0, KEY_READ | KEY_WOW64_64KEY, &cls) != ERROR_SUCCESS) continue;
        char sub[128];
        DWORD idx = 0;
        for (;;) {
            DWORD sub_len = sizeof sub;
            LONG rc = RegEnumKeyExA(cls, idx++, sub, &sub_len, NULL, NULL, NULL, NULL);
            if (rc == ERROR_NO_MORE_ITEMS) break;
            if (rc != ERROR_SUCCESS || sub_len != 4 ||
                !isdigit((unsigned char)sub[0]) || !isdigit((unsigned char)sub[1]) ||
                !isdigit((unsigned char)sub[2]) || !isdigit((unsigned char)sub[3])) continue;
            HKEY sk = NULL;
            if (RegOpenKeyExA(cls, sub, 0, KEY_READ | KEY_WOW64_64KEY, &sk) == ERROR_SUCCESS) {
                WCHAR val[1024];
                DWORD type = 0, val_len = sizeof val;
                if (RegQueryValueExW(sk, L"OpenCLDriverName", NULL, &type, (LPBYTE)val, &val_len) == ERROR_SUCCESS &&
                    (type == REG_SZ || type == REG_MULTI_SZ) && val_len >= sizeof(WCHAR) && val[0] != 0) {
                    count++;
                }
                RegCloseKey(sk);
            }
        }
        RegCloseKey(cls);
    }
#else
    // EN: When OCL_ICD_VENDORS is set, ocl-icd searches only that override path (resolving a
    // EN: bare filename like "nvidia.icd" inside the vendor dir). Otherwise Khronos OpenCL-ICD-Loader
    // EN: honors OPENCL_VENDOR_PATH, falling back to /etc/OpenCL/vendors and /usr/share/OpenCL/vendors.
    // RU: При заданной OCL_ICD_VENDORS загрузчик ocl-icd ищет только в этом пути (имя без '/'
    // RU: ищется в каталоге вендоров). Иначе учитывается OPENCL_VENDOR_PATH, затем системные каталоги.
    const char *env_icd = getenv("OCL_ICD_VENDORS");
    const char *vendor_path = getenv("OPENCL_VENDOR_PATH");
    if (env_icd && env_icd[0]) {
        if (!strchr(env_icd, '/')) {
            const char *dirs[3] = {
                (vendor_path && vendor_path[0]) ? vendor_path : NULL,
                "/etc/OpenCL/vendors",
                "/usr/share/OpenCL/vendors",
            };
            for (int di = 0; di < 3 && count == 0; di++) {
                if (!dirs[di]) continue;
                char full[1024];
                int fn = snprintf(full, sizeof full, "%s/%s", dirs[di], env_icd);
                if (fn > 0 && (size_t)fn < sizeof full) count += count_icd_path(full);
            }
        } else {
            count += count_icd_path(env_icd);
        }
    } else if (vendor_path && vendor_path[0]) {
        count += count_icd_path(vendor_path);
    } else {
        count += count_icd_path("/etc/OpenCL/vendors");
        count += count_icd_path("/usr/share/OpenCL/vendors");
    }
#endif
    return count;
}

static int check_dri_eacces(void) {
#ifdef _WIN32
    return 0;
#else
    DIR *dir = opendir("/dev/dri");
    if (!dir) return (errno == EACCES || errno == EPERM) ? 1 : 0;
    int eacces = 0;
    int dfd = dirfd(dir);
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, "renderD", 7) != 0 || !isdigit((unsigned char)de->d_name[7])) continue;
        if (dfd >= 0 && faccessat(dfd, de->d_name, R_OK | W_OK, AT_EACCESS) != 0) {
            if (errno == EACCES || errno == EPERM) eacces = 1;
        }
    }
    closedir(dir);
    return eacces;
#endif
}

static int check_w5addr_ok(char *path_out, size_t path_cap) {
    char p[4096];
#ifdef _WIN32
    snprintf(p, sizeof p, "%s/verify-go/w5addr.exe", root_dir);
    for (char *s = p; *s; s++) if (*s == '\\') *s = '/';
    WCHAR wp[4096];
    int ok = 0;
    if (MultiByteToWideChar(CP_UTF8, 0, p, -1, wp, 4096) > 0) {
        DWORD attr = GetFileAttributesW(wp);
        ok = (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }
#else
    snprintf(p, sizeof p, "%s/verify-go/w5addr", root_dir);
    int ok = (access(p, X_OK) == 0);
#endif
    if (path_out && path_cap) snprintf(path_out, path_cap, "%s", p);
    return ok;
}

static void add_dep(HwMissingDep *out, int *n, int max, const char *code, const char *sev,
                    const char *apt, const char *dnf, const char *pacman, const char *zypper,
                    const char *url, const char *cmd, const char *summary) {
    if (*n >= max) return;
    HwMissingDep *d = &out[(*n)++];
    memset(d, 0, sizeof *d);
    snprintf(d->code, sizeof d->code, "%s", code ? code : "");
    snprintf(d->severity, sizeof d->severity, "%s", sev ? sev : "warn");
    snprintf(d->pkg_apt, sizeof d->pkg_apt, "%s", apt ? apt : "");
    snprintf(d->pkg_dnf, sizeof d->pkg_dnf, "%s", dnf ? dnf : "");
    snprintf(d->pkg_pacman, sizeof d->pkg_pacman, "%s", pacman ? pacman : "");
    snprintf(d->pkg_zypper, sizeof d->pkg_zypper, "%s", zypper ? zypper : "");
    snprintf(d->url, sizeof d->url, "%s", url ? url : "");
    snprintf(d->command, sizeof d->command, "%s", cmd ? cmd : "");
    snprintf(d->summary, sizeof d->summary, "%s", summary ? summary : "");
}

int hwprobe_build_missing_deps_ex(const HwPciGpu *gpus, int n_gpus,
                                  int cuda_avail, int cuda_crashed,
                                  int ocl_avail, int ocl_crashed,
                                  int ocl_has_nv, int ocl_has_amd, int ocl_has_intel,
                                  int icd_count, int dri_eacces,
                                  int w5addr_ok, int is_linux,
                                  HwMissingDep *out, int max) {
    int n = 0;
    int has_nv = 0, has_amd = 0, has_intel = 0, has_basic = 0;
    for (int i = 0; i < n_gpus; i++) {
        if (gpus[i].vendor_id == 0x10DEu) has_nv = 1;
        else if (gpus[i].vendor_id == 0x1002u) has_amd = 1;
        else if (gpus[i].vendor_id == 0x8086u) has_intel = 1;
        if (gpus[i].is_basic_adapter) has_basic = 1;
    }

    if (!w5addr_ok) {
        const char *w5_cmd = is_linux ? "go build -o verify-go/w5addr ./verify-go"
                                      : "go build -o verify-go/w5addr.exe ./verify-go";
        add_dep(out, &n, max, "w5addr_missing", "warn",
                "", "", "", "", "", w5_cmd,
                "verify-go/w5addr verifier binary is missing; hits will be marked UNVERIFIED");
    }
    if (has_basic && !cuda_avail && !ocl_avail) {
        add_dep(out, &n, max, "basic_display_adapter", "warn",
                "", "", "", "", "", "",
                "Microsoft Basic Display Adapter detected; install your vendor GPU driver (NVIDIA/AMD/Intel)");
    }
    if (cuda_crashed) {
        const char *sum = ocl_avail ? "CUDA driver crashed during isolated probe; OpenCL or CPU will be used"
                                    : "CUDA driver crashed during isolated probe; CPU fallback will be used";
        add_dep(out, &n, max, "cuda_driver_crashed", "warn",
                "", "", "", "", "https://www.nvidia.com/drivers", "", sum);
    }
    if (ocl_crashed) {
        const char *sum = cuda_avail ? "OpenCL ICD crashed during isolated probe; CUDA or CPU will be used"
                                     : "OpenCL ICD crashed during isolated probe; CPU fallback will be used";
        add_dep(out, &n, max, "opencl_driver_crashed", "warn",
                "", "", "", "", "", "", sum);
    }
    if (has_nv && !cuda_avail && !cuda_crashed) {
        add_dep(out, &n, max, "cuda_driver_missing", ocl_has_nv ? "info" : "warn",
                "", "", "", "",
                "https://www.nvidia.com/drivers", "",
                ocl_has_nv
                    ? "NVIDIA GPU is running on OpenCL; install an NVIDIA driver with CUDA for faster search"
                    : "NVIDIA GPU detected without working CUDA driver (CPU search still works)");
    }
    if (dri_eacces) {
        add_dep(out, &n, max, "dri_permission_denied", "warn",
                "", "", "", "", "",
                "sudo usermod -aG render,video \"$USER\"",
                "Access denied to /dev/dri/renderD*; add your user to render and video groups and re-login");
    }
    // EN: Check per-vendor OpenCL availability so a working NVIDIA OpenCL ICD on a hybrid
    // EN: system does not suppress missing AMD/Intel ICD recommendations.
    // RU: Проверяем наличие OpenCL по каждому вендору, чтобы рабочий NVIDIA ICD на гибридной
    // RU: системе не скрывал рекомендации по отсутствующему AMD/Intel ICD.
    int need_intel = has_intel && !ocl_has_intel;
    int need_amd = has_amd && !ocl_has_amd;
    if ((need_amd || need_intel) && !ocl_crashed && !dri_eacces) {
        if (!ocl_avail && icd_count == 0) {
            add_dep(out, &n, max, "opencl_icd_loader_missing", "warn",
                    is_linux ? "ocl-icd-libopencl1" : "",
                    is_linux ? "ocl-icd" : "",
                    is_linux ? "ocl-icd" : "",
                    is_linux ? "libOpenCL1" : "",
                    "", "",
                    is_linux ? "OpenCL ICD loader or vendor ICD is missing"
                             : "No OpenCL ICD detected; install your GPU vendor driver");
        }
        if (need_intel) {
            add_dep(out, &n, max, "intel_opencl_icd_missing", "warn",
                    is_linux ? "intel-opencl-icd" : "",
                    is_linux ? "intel-compute-runtime" : "",
                    is_linux ? "intel-compute-runtime" : "",
                    is_linux ? "intel-opencl" : "",
                    "https://www.intel.com/download-center", "",
                    "Intel GPU detected without OpenCL ICD");
        }
        if (need_amd) {
            add_dep(out, &n, max, "amd_opencl_icd_missing", "warn",
                    is_linux ? "mesa-opencl-icd" : "",
                    is_linux ? "mesa-libOpenCL" : "",
                    is_linux ? "opencl-mesa" : "",
                    is_linux ? "Mesa-libOpenCL" : "",
                    "https://www.amd.com/support", "",
                    "AMD GPU detected without OpenCL ICD");
        }
    }
    return n;
}

int hwprobe_build_missing_deps(const HwPciGpu *gpus, int n_gpus,
                               int cuda_avail, int cuda_crashed,
                               int ocl_avail, int ocl_crashed,
                               int icd_count, int dri_eacces,
                               int w5addr_ok, int is_linux,
                               HwMissingDep *out, int max) {
    return hwprobe_build_missing_deps_ex(gpus, n_gpus, cuda_avail, cuda_crashed,
                                         ocl_avail, ocl_crashed,
                                         ocl_avail, ocl_avail, ocl_avail,
                                         icd_count, dri_eacces, w5addr_ok, is_linux,
                                         out, max);
}

int hwprobe_cmd(int json_out) {
    HwPciGpu pci_gpus[HWPROBE_MAX_PCI_GPUS];
    int n_pci = scan_pci_gpus(pci_gpus, HWPROBE_MAX_PCI_GPUS);

    ProbeReport probes;
    PhysicalDevice devs[MAX_PHYS_DEVICES];
    int n_devs = device_enumerate_all(devs, MAX_PHYS_DEVICES, &probes);

    int icd_count = count_opencl_icds();
    int dri_eacces = check_dri_eacces();
    char w5_path[4096] = "";
    int w5_ok = check_w5addr_ok(w5_path, sizeof w5_path);

#ifdef __linux__
    const int is_linux = 1;
#else
    const int is_linux = 0;
#endif
    int ocl_has_nv = 0, ocl_has_amd = 0, ocl_has_intel = 0;
    for (int i = 0; i < probes.opencl.n_devices; i++) {
        uint32_t vid = probes.opencl.devices[i].vendor_id;
        if (vid == 0x10DEu) ocl_has_nv = 1;
        else if (vid == 0x1002u) ocl_has_amd = 1;
        else if (vid == 0x8086u) ocl_has_intel = 1;
    }
    HwMissingDep deps[HWPROBE_MAX_DEPS];
    int n_deps = hwprobe_build_missing_deps_ex(pci_gpus, n_pci,
                                               probes.cuda.available, probes.cuda.crashed,
                                               probes.opencl.available, probes.opencl.crashed,
                                               ocl_has_nv, ocl_has_amd, ocl_has_intel,
                                               icd_count, dri_eacces, w5_ok, is_linux,
                                               deps, HWPROBE_MAX_DEPS);

    Sha512SimdKind best_simd = sha512_simd_best();
    uint32_t simd_mask = sha512_simd_available_mask();
    int cores = cpu_count();

    if (!json_out) {
        printf(tr("CPU: %d logical threads, best SIMD: %s\n",
                  "CPU: %d логических потоков, лучший SIMD: %s\n"),
               cores, sha512_simd_name(best_simd));
        printf(tr("PCI GPUs detected: %d\n", "Найдено PCI GPU: %d\n"), n_pci);
        for (int i = 0; i < n_pci; i++)
            printf("  [%d] %s (%s, %04x:%04x) %s\n", i, pci_gpus[i].name, pci_gpus[i].vendor,
                   (unsigned)pci_gpus[i].vendor_id, (unsigned)pci_gpus[i].device_id, pci_gpus[i].pci_slot);
        printf(tr("OpenCL ICDs: %d, w5addr: %s\n", "OpenCL ICD: %d, w5addr: %s\n"),
               icd_count, w5_ok ? "ok" : "missing");
        printf(tr("Backends: cuda=%s opencl=%s cpu=%s\n", "Бэкенды: cuda=%s opencl=%s cpu=%s\n"),
               probes.cuda.available ? "ok" : (probes.cuda.crashed ? "crashed" : "unavailable"),
               probes.opencl.available ? "ok" : (probes.opencl.crashed ? "crashed" : "unavailable"),
               probes.cpu.available ? "ok" : "unavailable");
        if (n_deps > 0) {
            printf(tr("Recommendations (%d):\n", "Рекомендации (%d):\n"), n_deps);
            for (int i = 0; i < n_deps; i++)
                printf("  [%s] %s: %s\n", deps[i].severity, deps[i].code, deps[i].summary);
        }
        return 0;
    }

    JsonBuf jb;
    jb_init(&jb);
    jb_printf(&jb, "{\"v\":1,\"os\":");
#ifdef _WIN32
    jb_string(&jb, "windows");
#elif defined(__linux__)
    jb_string(&jb, "linux");
#else
    jb_string(&jb, "other");
#endif
    jb_printf(&jb, ",\"cpu\":{\"cores\":%d,\"best_simd\":", cores);
    jb_string(&jb, sha512_simd_name(best_simd));
    jb_printf(&jb, ",\"simd_mask\":%u},\"pci_gpus\":[", (unsigned)simd_mask);
    for (int i = 0; i < n_pci; i++) {
        jb_printf(&jb, "%s{\"vendor_id\":%u,\"device_id\":%u,\"vendor\":",
                  i ? "," : "", (unsigned)pci_gpus[i].vendor_id, (unsigned)pci_gpus[i].device_id);
        jb_string(&jb, pci_gpus[i].vendor);
        jb_printf(&jb, ",\"name\":");
        jb_string(&jb, pci_gpus[i].name);
        jb_printf(&jb, ",\"slot\":");
        jb_string(&jb, pci_gpus[i].pci_slot);
        jb_printf(&jb, ",\"basic_adapter\":%s}", pci_gpus[i].is_basic_adapter ? "true" : "false");
    }
    jb_printf(&jb, "],\"icd_count\":%d,\"dri_permission_denied\":%s,\"w5addr\":{\"ok\":%s,\"path\":",
              icd_count, dri_eacces ? "true" : "false", w5_ok ? "true" : "false");
    jb_string(&jb, w5_path);
    jb_printf(&jb, "},\"probes\":{\"cuda\":{\"available\":%s,\"crashed\":%s,\"error\":",
              probes.cuda.available ? "true" : "false", probes.cuda.crashed ? "true" : "false");
    jb_string(&jb, probes.cuda.error);
    jb_printf(&jb, ",\"device_count\":%d},\"opencl\":{\"available\":%s,\"crashed\":%s,\"error\":",
              probes.cuda.n_devices,
              probes.opencl.available ? "true" : "false", probes.opencl.crashed ? "true" : "false");
    jb_string(&jb, probes.opencl.error);
    jb_printf(&jb, ",\"device_count\":%d},\"cpu\":{\"available\":%s,\"crashed\":%s,\"error\":",
              probes.opencl.n_devices,
              probes.cpu.available ? "true" : "false", probes.cpu.crashed ? "true" : "false");
    jb_string(&jb, probes.cpu.error);
    jb_printf(&jb, ",\"device_count\":%d}},\"device_count\":%d,\"devices\":",
              probes.cpu.n_devices, n_devs);
    device_append_list_json(&jb, devs, n_devs);
    jb_printf(&jb, ",\"missing_deps\":[");
    for (int i = 0; i < n_deps; i++) {
        const HwMissingDep *d = &deps[i];
        jb_printf(&jb, "%s{\"code\":", i ? "," : "");
        jb_string(&jb, d->code);
        jb_printf(&jb, ",\"severity\":");
        jb_string(&jb, d->severity);
        jb_printf(&jb, ",\"packages\":{\"apt\":");
        jb_string(&jb, d->pkg_apt);
        jb_printf(&jb, ",\"dnf\":");
        jb_string(&jb, d->pkg_dnf);
        jb_printf(&jb, ",\"pacman\":");
        jb_string(&jb, d->pkg_pacman);
        jb_printf(&jb, ",\"zypper\":");
        jb_string(&jb, d->pkg_zypper);
        jb_printf(&jb, "},\"url\":");
        jb_string(&jb, d->url);
        jb_printf(&jb, ",\"command\":");
        jb_string(&jb, d->command);
        jb_printf(&jb, ",\"summary\":");
        jb_string(&jb, d->summary);
        jb_printf(&jb, "}");
    }
    jb_printf(&jb, "]}");
    if (!jb_ok(&jb)) {
        jb_free(&jb);
        die("out of memory");
    }
    printf("%s\n", jb_text(&jb));
    jb_free(&jb);
    return 0;
}
