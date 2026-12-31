// EN: device.c - isolated backend probing, cross-backend deduplication, scoring and live handle
// EN: resolution (see device.h). Keeps broken OpenCL/CUDA ICD crashes contained inside a short
// EN: child process so the parent never crashes or stalls during enumeration.
// RU: device.c - изолированный опрос бэкендов, кросс-бэкенд дедупликация, ранжирование и
// RU: получение живых хэндлов (см. device.h). Сбои битых OpenCL/CUDA ICD остаются внутри
// RU: короткого дочернего процесса, не роняя родительский процесс.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "json.h"
#include "gpulock.h"
#include "device.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

static const char HEXD[] = "0123456789abcdef";

int device_parse_backend(const char *s) {
    if (!s || !s[0]) return -1;
    if (!strcmp(s, "auto"))   return BACKEND_NONE;
    if (!strcmp(s, "cuda"))   return BACKEND_CUDA;
    if (!strcmp(s, "opencl")) return BACKEND_OPENCL;
    if (!strcmp(s, "cpu"))    return BACKEND_CPU;
    return -1;
}

const char *device_backend_name(BackendKind kind) {
    switch (kind) {
    case BACKEND_CUDA:   return "cuda";
    case BACKEND_OPENCL: return "opencl";
    case BACKEND_CPU:    return "cpu";
    default:             return "none";
    }
}

const char *device_kind_name(DeviceKind kind) {
    switch (kind) {
    case DEV_TYPE_DGPU: return "dgpu";
    case DEV_TYPE_IGPU: return "igpu";
    case DEV_TYPE_CPU:  return "cpu";
    }
    return "dgpu";
}

const ComputeBackend *device_backend_by_kind(BackendKind kind) {
    switch (kind) {
    case BACKEND_CUDA:   return &g_backend_cuda;
    case BACKEND_OPENCL: return &g_backend_opencl;
    case BACKEND_CPU:    return &g_backend_cpu;
    default:             return NULL;
    }
}

const ProbeStatus *device_probe_status(const ProbeReport *probes, BackendKind kind) {
    if (!probes) return NULL;
    switch (kind) {
    case BACKEND_CUDA:   return &probes->cuda;
    case BACKEND_OPENCL: return &probes->opencl;
    case BACKEND_CPU:    return &probes->cpu;
    default:             return NULL;
    }
}

static void uuid_to_hex(const uint8_t uuid[16], char out[33]) {
    for (int k = 0; k < 16; k++) {
        out[2 * k]     = HEXD[uuid[k] >> 4];
        out[2 * k + 1] = HEXD[uuid[k] & 15];
    }
    out[32] = 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex_to_uuid(const char *s, uint8_t uuid[16]) {
    if (!s || strlen(s) != 32) return 0;
    for (int k = 0; k < 16; k++) {
        int hi = hex_val(s[2 * k]);
        int lo = hex_val(s[2 * k + 1]);
        if (hi < 0 || lo < 0) return 0;
        uuid[k] = (uint8_t)((hi << 4) | lo);
    }
    return 1;
}

int device_compute_key(const BackendDeviceDesc *d, int fallback_index, char *out, size_t cap) {
    if (!d || !out || cap == 0) return -1;
    if (d->kind == DEV_TYPE_CPU) {
        int w = snprintf(out, cap, "cpu:host");
        return (w < 0 || (size_t)w >= cap) ? -1 : 0;
    }
    if (d->has_uuid) {
        int nz = 0;
        for (int k = 0; k < 16; k++) nz |= d->uuid[k];
        if (nz) {
            if (cap < 5 + 32 + 1) return -1;
            memcpy(out, "uuid:", 5);
            uuid_to_hex(d->uuid, out + 5);
            return 0;
        }
    }
    if (d->has_pci && (d->pci_domain || d->pci_bus || d->pci_device || d->pci_function)) {
        int w = snprintf(out, cap, "pci:%04x:%02x:%02x.%x",
                         d->pci_domain, d->pci_bus, d->pci_device, d->pci_function);
        return (w < 0 || (size_t)w >= cap) ? -1 : 0;
    }
    int w = snprintf(out, cap, "fallback:%u:%llu:%d:%s",
                     d->vendor_id, (unsigned long long)d->global_mem,
                     fallback_index, d->name);
    return (w < 0 || (size_t)w >= cap) ? -1 : 0;
}

static int backend_pref_rank(uint32_t vendor_id, BackendKind bk) {
    if (vendor_id == 0x10DEu) {
        if (bk == BACKEND_CUDA)   return 0;
        if (bk == BACKEND_OPENCL) return 1;
    }
    if (bk == BACKEND_OPENCL) return 0;
    if (bk == BACKEND_CUDA)   return 1;
    if (bk == BACKEND_CPU)    return 2;
    return 9;
}

static int is_low_cu_igpu(const PhysicalDevice *pd) {
    return pd->kind == DEV_TYPE_IGPU && pd->compute_units > 0 && pd->compute_units <= 2;
}

static int compute_score(const PhysicalDevice *pd) {
    // EN: Ordering: dGPU -> normal iGPU -> strong CPU (AVX2/AVX-512F) -> low-CU iGPU -> plain CPU.
    // RU: Порядок: dGPU -> обычный iGPU -> сильный CPU (AVX2/AVX-512F) -> low-CU iGPU -> обычный CPU.
    if (pd->kind == DEV_TYPE_CPU)
        return (pd->flags & DEV_FLAG_STRONG_CPU) ? 5000 : 1;
    int score = pd->kind == DEV_TYPE_DGPU ? 100000 : (is_low_cu_igpu(pd) ? 2000 : 10000);
    if (pd->n_backends > 0 && pd->backends[0].backend == BACKEND_CUDA) score += 500;
    else if (pd->n_backends > 0 && pd->backends[0].backend == BACKEND_OPENCL) score += 200;
    int cu_pts = (int)(pd->compute_units > 500 ? 500 : pd->compute_units) * 100;
    int mem_gb = (int)(pd->global_mem / (1024ULL * 1024ULL * 1024ULL));
    if (mem_gb > 512) mem_gb = 512;
    return score + cu_pts + mem_gb;
}

static int uuid_is_nonzero(const uint8_t uuid[16]) {
    int nz = 0;
    for (int k = 0; k < 16; k++) nz |= uuid[k];
    return nz != 0;
}

static int pci_is_nonzero(uint32_t dom, uint32_t bus, uint32_t dev, uint32_t fn) {
    return (dom || bus || dev || fn);
}

static int same_physical(const PhysicalDevice *pd, const BackendDeviceDesc *d) {
    if (pd->kind == DEV_TYPE_CPU && d->kind == DEV_TYPE_CPU) return 1;
    if (pd->kind == DEV_TYPE_CPU || d->kind == DEV_TYPE_CPU) return 0;
    if (pd->has_uuid && d->has_uuid &&
        uuid_is_nonzero(pd->uuid) && uuid_is_nonzero(d->uuid)) {
        if (memcmp(pd->uuid, d->uuid, 16) == 0) return 1;
    }
    if (pd->has_pci && d->has_pci &&
        pci_is_nonzero(pd->pci_domain, pd->pci_bus, pd->pci_device, pd->pci_function) &&
        pci_is_nonzero(d->pci_domain, d->pci_bus, d->pci_device, d->pci_function) &&
        pd->pci_domain == d->pci_domain &&
        pd->pci_bus == d->pci_bus &&
        pd->pci_device == d->pci_device &&
        pd->pci_function == d->pci_function) {
        return 1;
    }
    return 0;
}

static void sort_pd_backends(PhysicalDevice *pd) {
    for (int i = 0; i < pd->n_backends; i++) {
        for (int j = i + 1; j < pd->n_backends; j++) {
            int ri = backend_pref_rank(pd->vendor_id, pd->backends[i].backend);
            int rj = backend_pref_rank(pd->vendor_id, pd->backends[j].backend);
            if (rj < ri) {
                BackendDeviceDesc tmp = pd->backends[i];
                pd->backends[i] = pd->backends[j];
                pd->backends[j] = tmp;
            }
        }
    }
}

static int cmp_phys_dev(const void *a, const void *b) {
    const PhysicalDevice *pa = (const PhysicalDevice *)a;
    const PhysicalDevice *pb = (const PhysicalDevice *)b;
    if (pa->recommended_score != pb->recommended_score)
        return pb->recommended_score - pa->recommended_score;
    if (pa->kind != pb->kind) return (int)pa->kind - (int)pb->kind;
    if (pa->has_uuid && pb->has_uuid) {
        int c = memcmp(pa->uuid, pb->uuid, 16);
        if (c != 0) return c;
    }
    if (pa->has_pci && pb->has_pci) {
        if (pa->pci_domain != pb->pci_domain) return pa->pci_domain < pb->pci_domain ? -1 : 1;
        if (pa->pci_bus != pb->pci_bus)       return pa->pci_bus < pb->pci_bus ? -1 : 1;
        if (pa->pci_device != pb->pci_device) return pa->pci_device < pb->pci_device ? -1 : 1;
        if (pa->pci_function != pb->pci_function) return pa->pci_function < pb->pci_function ? -1 : 1;
    }
    if (pa->vendor_id != pb->vendor_id) return pa->vendor_id < pb->vendor_id ? -1 : 1;
    if (pa->global_mem != pb->global_mem) return pa->global_mem > pb->global_mem ? -1 : 1;
    return strcmp(pa->name, pb->name);
}

int device_dedup_and_sort(const BackendDeviceDesc *raw, int n_raw,
                          PhysicalDevice *out, int max) {
    int n_out = 0;
    for (int i = 0; i < n_raw; i++) {
        const BackendDeviceDesc *d = &raw[i];
        // EN: Skip OpenCL CPU ICDs so they never duplicate the native CPU SIMD backend.
        // RU: Пропускаем OpenCL CPU ICD, чтобы не дублировать нативный CPU SIMD бэкенд.
        if (d->backend == BACKEND_OPENCL && d->kind == DEV_TYPE_CPU) continue;

        int match = -1;
        for (int k = 0; k < n_out; k++) {
            if (same_physical(&out[k], d)) { match = k; break; }
        }
        if (match < 0) {
            if (n_out >= max) continue;
            PhysicalDevice *pd = &out[n_out++];
            memset(pd, 0, sizeof *pd);
            pd->kind = d->kind;
            pd->vendor_id = d->vendor_id;
            pd->global_mem = d->global_mem;
            pd->compute_units = d->compute_units;
            pd->flags = d->flags;
            pd->has_uuid = d->has_uuid;
            if (d->has_uuid) memcpy(pd->uuid, d->uuid, 16);
            pd->has_pci = d->has_pci;
            pd->pci_domain = d->pci_domain;
            pd->pci_bus = d->pci_bus;
            pd->pci_device = d->pci_device;
            pd->pci_function = d->pci_function;
            snprintf(pd->name, sizeof pd->name, "%s", d->name);
            snprintf(pd->runtime_ver, sizeof pd->runtime_ver, "%s", d->runtime_ver);
            snprintf(pd->driver_ver, sizeof pd->driver_ver, "%s", d->driver_ver);
            pd->backends[pd->n_backends++] = *d;
        } else {
            PhysicalDevice *pd = &out[match];
            int dup_be = 0;
            for (int b = 0; b < pd->n_backends; b++)
                if (pd->backends[b].backend == d->backend) { dup_be = 1; break; }
            if (!dup_be && pd->n_backends < MAX_DEV_BACKENDS)
                pd->backends[pd->n_backends++] = *d;
            // Merge missing UUID/PCI/vendor/mem metadata from the second backend.
            if (!pd->has_uuid && d->has_uuid) {
                memcpy(pd->uuid, d->uuid, 16);
                pd->has_uuid = 1;
            }
            if (!pd->has_pci && d->has_pci) {
                pd->pci_domain = d->pci_domain;
                pd->pci_bus = d->pci_bus;
                pd->pci_device = d->pci_device;
                pd->pci_function = d->pci_function;
                pd->has_pci = 1;
            }
            if (!pd->vendor_id && d->vendor_id) pd->vendor_id = d->vendor_id;
            if (d->global_mem > pd->global_mem) pd->global_mem = d->global_mem;
            if (d->compute_units > pd->compute_units) pd->compute_units = d->compute_units;
            pd->flags |= d->flags;
            if (d->kind == DEV_TYPE_IGPU && pd->kind == DEV_TYPE_DGPU) pd->kind = DEV_TYPE_IGPU;
        }
    }

    for (int i = 0; i < n_out; i++) {
        PhysicalDevice *pd = &out[i];
        sort_pd_backends(pd);
        if (pd->n_backends > 0) {
            snprintf(pd->runtime_ver, sizeof pd->runtime_ver, "%s", pd->backends[0].runtime_ver);
            if (pd->backends[0].driver_ver[0])
                snprintf(pd->driver_ver, sizeof pd->driver_ver, "%s", pd->backends[0].driver_ver);
            if (pd->backends[0].name[0])
                snprintf(pd->name, sizeof pd->name, "%s", pd->backends[0].name);
        }
        pd->recommended_score = compute_score(pd);
        if (pd->kind == DEV_TYPE_IGPU && pd->compute_units > 0 && pd->compute_units <= 2)
            snprintf(pd->warning, sizeof pd->warning, "low_cu_igpu");
        else
            pd->warning[0] = 0;
    }

    if (n_out > 1) qsort(out, (size_t)n_out, sizeof *out, cmp_phys_dev);

    // EN: Compute canonical device_key and lock_file AFTER qsort() so fallback keys use the
    // EN: final deterministic sorted index i regardless of raw backend enumeration order.
    // RU: Вычисляем device_key и lock_file ПОСЛЕ qsort(), чтобы fallback-ключи использовали
    // RU: итоговый детерминированный индекс i независимо от порядка обхода бэкендов.
    for (int i = 0; i < n_out; i++) {
        PhysicalDevice *pd = &out[i];
        BackendDeviceDesc key_src;
        memset(&key_src, 0, sizeof key_src);
        key_src.kind = pd->kind;
        key_src.vendor_id = pd->vendor_id;
        key_src.global_mem = pd->global_mem;
        key_src.has_uuid = pd->has_uuid;
        memcpy(key_src.uuid, pd->uuid, 16);
        key_src.has_pci = pd->has_pci;
        key_src.pci_domain = pd->pci_domain;
        key_src.pci_bus = pd->pci_bus;
        key_src.pci_device = pd->pci_device;
        key_src.pci_function = pd->pci_function;
        snprintf(key_src.name, sizeof key_src.name, "%s", pd->name);
        device_compute_key(&key_src, i, pd->device_key, sizeof pd->device_key);
        gpu_lock_filename(pd->device_key, pd->lock_file, sizeof pd->lock_file);
    }
    return n_out;
}

// ---------------------------------------------------------------- minimal JSON parser for probe output

static const char *skip_ws(const char *p) {
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static int parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(p[i]);
        if (h < 0) return 0;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return 1;
}

static void append_utf8(char *out, size_t cap, size_t *o, uint32_t cp) {
    if (cp <= 0x7Fu) {
        if (*o + 1 < cap) out[(*o)++] = (char)cp;
    } else if (cp <= 0x7FFu) {
        if (*o + 2 < cap) {
            out[(*o)++] = (char)(0xC0u | (cp >> 6));
            out[(*o)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0xFFFFu) {
        if (*o + 3 < cap) {
            out[(*o)++] = (char)(0xE0u | (cp >> 12));
            out[(*o)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*o)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*o + 4 < cap) {
            out[(*o)++] = (char)(0xF0u | (cp >> 18));
            out[(*o)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*o)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*o)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static const char *parse_json_str(const char *p, char *out, size_t cap) {
    p = skip_ws(p);
    if (*p != '"') return NULL;
    p++;
    size_t o = 0;
    while (*p && *p != '"') {
        unsigned char uc = (unsigned char)*p++;
        if (uc < 0x20u) return NULL;
        if (uc == '\\') {
            if (!*p) return NULL;
            char e = *p++;
            switch (e) {
            case '"':  if (o + 1 < cap) out[o++] = '"';  break;
            case '\\': if (o + 1 < cap) out[o++] = '\\'; break;
            case '/':  if (o + 1 < cap) out[o++] = '/';  break;
            case 'b':  if (o + 1 < cap) out[o++] = '\b'; break;
            case 'f':  if (o + 1 < cap) out[o++] = '\f'; break;
            case 'n':  if (o + 1 < cap) out[o++] = '\n'; break;
            case 'r':  if (o + 1 < cap) out[o++] = '\r'; break;
            case 't':  if (o + 1 < cap) out[o++] = '\t'; break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(p, &cp)) return NULL;
                p += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    if (p[0] != '\\' || p[1] != 'u') return NULL;
                    uint32_t lo = 0;
                    if (!parse_hex4(p + 2, &lo) || lo < 0xDC00u || lo > 0xDFFFu) return NULL;
                    p += 6;
                    cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    return NULL;
                }
                append_utf8(out, cap, &o, cp);
                break;
            }
            default:
                return NULL;
            }
        } else {
            if (o + 1 < cap) out[o++] = (char)uc;
        }
    }
    if (*p != '"') return NULL;
    if (cap) out[o] = 0;
    return p + 1;
}

static const char *parse_json_u64(const char *p, uint64_t *out) {
    p = skip_ws(p);
    if (!isdigit((unsigned char)*p)) return NULL;
    uint64_t v = 0;
    while (isdigit((unsigned char)*p)) {
        uint64_t d = (uint64_t)(*p - '0');
        if (v > (UINT64_MAX - d) / 10u) return NULL;
        v = v * 10u + d;
        p++;
    }
    *out = v;
    return p;
}

static const char *parse_json_bool(const char *p, int *out) {
    p = skip_ws(p);
    if (!strncmp(p, "true", 4))  { *out = 1; return p + 4; }
    if (!strncmp(p, "false", 5)) { *out = 0; return p + 5; }
    return NULL;
}

static const char *skip_json_number(const char *p) {
    if (*p == '-') p++;
    if (!isdigit((unsigned char)*p)) return NULL;
    if (*p == '0') p++;
    else while (isdigit((unsigned char)*p)) p++;
    if (*p == '.') {
        p++;
        if (!isdigit((unsigned char)*p)) return NULL;
        while (isdigit((unsigned char)*p)) p++;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!isdigit((unsigned char)*p)) return NULL;
        while (isdigit((unsigned char)*p)) p++;
    }
    return p;
}

static const char *skip_json_value(const char *p) {
    p = skip_ws(p);
    if (*p == '"') {
        char dummy[8];
        return parse_json_str(p, dummy, sizeof dummy);
    }
    if (!strncmp(p, "true", 4))  return p + 4;
    if (!strncmp(p, "false", 5)) return p + 5;
    if (!strncmp(p, "null", 4))  return p + 4;
    if (*p == '-' || isdigit((unsigned char)*p)) return skip_json_number(p);
    if (*p == '{' || *p == '[') {
        char stack[32];
        int sp = 0;
        stack[sp++] = *p == '{' ? '}' : ']';
        p++;
        while (*p && sp > 0) {
            p = skip_ws(p);
            if (*p == '"') {
                char dummy[8];
                p = parse_json_str(p, dummy, sizeof dummy);
                if (!p) return NULL;
                continue;
            }
            if (*p == '{' || *p == '[') {
                if (sp >= (int)sizeof stack) return NULL;
                stack[sp++] = *p == '{' ? '}' : ']';
                p++;
                continue;
            }
            if (*p == '}' || *p == ']') {
                if (stack[sp - 1] != *p) return NULL;
                sp--;
                p++;
                continue;
            }
            if (*p == ':' || *p == ',') { p++; continue; }
            if (!strncmp(p, "true", 4))  { p += 4; continue; }
            if (!strncmp(p, "false", 5)) { p += 5; continue; }
            if (!strncmp(p, "null", 4))  { p += 4; continue; }
            if (*p == '-' || isdigit((unsigned char)*p)) {
                p = skip_json_number(p);
                if (!p) return NULL;
                continue;
            }
            return NULL;
        }
        return sp == 0 ? p : NULL;
    }
    return NULL;
}

static const char *parse_probe_device(const char *p, BackendKind kind, BackendDeviceDesc *d) {
    memset(d, 0, sizeof *d);
    d->backend = kind;
    p = skip_ws(p);
    if (*p != '{') return NULL;
    p++;
    int has_uuid_flag = 0, uuid_parsed = 0, has_pci_flag = 0;
    p = skip_ws(p);
    if (*p == '}') return p + 1;
    for (;;) {
        char key[64] = "";
        p = parse_json_str(p, key, sizeof key);
        if (!p) return NULL;
        p = skip_ws(p);
        if (*p != ':') return NULL;
        p++;
        uint64_t uv = 0;
        int bv = 0;
        if (!strcmp(key, "name")) p = parse_json_str(p, d->name, sizeof d->name);
        else if (!strcmp(key, "runtime_ver")) p = parse_json_str(p, d->runtime_ver, sizeof d->runtime_ver);
        else if (!strcmp(key, "driver_ver")) p = parse_json_str(p, d->driver_ver, sizeof d->driver_ver);
        else if (!strcmp(key, "type")) {
            char tk[16] = "";
            p = parse_json_str(p, tk, sizeof tk);
            if (!strcmp(tk, "igpu")) d->kind = DEV_TYPE_IGPU;
            else if (!strcmp(tk, "cpu")) d->kind = DEV_TYPE_CPU;
            else d->kind = DEV_TYPE_DGPU;
        } else if (!strcmp(key, "vendor_id")) {
            p = parse_json_u64(p, &uv); d->vendor_id = (uint32_t)uv;
        } else if (!strcmp(key, "global_mem")) {
            p = parse_json_u64(p, &d->global_mem);
        } else if (!strcmp(key, "max_alloc")) {
            p = parse_json_u64(p, &d->max_alloc);
        } else if (!strcmp(key, "compute_units")) {
            p = parse_json_u64(p, &uv); d->compute_units = (uint32_t)uv;
        } else if (!strcmp(key, "ordinal")) {
            p = parse_json_u64(p, &uv); d->backend_ordinal = (int)uv;
        } else if (!strcmp(key, "flags")) {
            p = parse_json_u64(p, &uv); d->flags = (int)uv;
        } else if (!strcmp(key, "has_uuid")) {
            p = parse_json_bool(p, &bv); has_uuid_flag = bv;
        } else if (!strcmp(key, "uuid")) {
            char us[64] = "";
            p = parse_json_str(p, us, sizeof us);
            if (p && hex_to_uuid(us, d->uuid)) uuid_parsed = 1;
        } else if (!strcmp(key, "has_pci")) {
            p = parse_json_bool(p, &bv); has_pci_flag = bv;
        } else if (!strcmp(key, "pci_domain")) {
            p = parse_json_u64(p, &uv); d->pci_domain = (uint32_t)uv;
        } else if (!strcmp(key, "pci_bus")) {
            p = parse_json_u64(p, &uv); d->pci_bus = (uint32_t)uv;
        } else if (!strcmp(key, "pci_device")) {
            p = parse_json_u64(p, &uv); d->pci_device = (uint32_t)uv;
        } else if (!strcmp(key, "pci_function")) {
            p = parse_json_u64(p, &uv); d->pci_function = (uint32_t)uv;
        } else {
            p = skip_json_value(p);
        }
        if (!p) return NULL;
        p = skip_ws(p);
        if (*p == ',') { p++; p = skip_ws(p); continue; } // EN: trailing comma fails next parse_json_str | RU: висячая запятая отклоняется
        if (*p == '}') {
            d->has_uuid = has_uuid_flag && uuid_parsed && uuid_is_nonzero(d->uuid);
            if (!d->has_uuid) memset(d->uuid, 0, sizeof d->uuid);
            d->has_pci = has_pci_flag && pci_is_nonzero(d->pci_domain, d->pci_bus, d->pci_device, d->pci_function);
            return p + 1;
        }
        return NULL;
    }
}

int device_parse_probe_json(const char *json, BackendKind kind, ProbeStatus *out) {
    memset(out, 0, sizeof *out);
    if (!json || !json[0]) return 0;
    const char *p = skip_ws(json);
    if (*p != '{') return 0;
    p++;
    int saw_v = 0;
    p = skip_ws(p);
    if (*p == '}') return 0;
    for (;;) {
        char key[64] = "";
        p = parse_json_str(p, key, sizeof key);
        if (!p) return 0;
        p = skip_ws(p);
        if (*p != ':') return 0;
        p++;
        uint64_t uv = 0;
        int bv = 0;
        if (!strcmp(key, "v")) {
            p = parse_json_u64(p, &uv);
            saw_v = (p && uv >= 1);
        } else if (!strcmp(key, "available")) {
            p = parse_json_bool(p, &bv);
            out->available = bv;
        } else if (!strcmp(key, "error")) {
            p = parse_json_str(p, out->error, sizeof out->error);
        } else if (!strcmp(key, "devices")) {
            p = skip_ws(p);
            if (*p != '[') return 0;
            p++;
            p = skip_ws(p);
            if (*p != ']') {
                for (;;) {
                    BackendDeviceDesc tmp;
                    p = parse_probe_device(p, kind, &tmp);
                    if (!p) return 0;
                    if (out->n_devices < MAX_PHYS_DEVICES)
                        out->devices[out->n_devices++] = tmp;
                    p = skip_ws(p);
                    if (*p == ',') { p++; continue; }
                    if (*p == ']') break;
                    return 0;
                }
            }
            p++;
        } else {
            p = skip_json_value(p);
        }
        if (!p) return 0;
        p = skip_ws(p);
        if (*p == ',') { p++; p = skip_ws(p); continue; }
        if (*p == '}') {
            p = skip_ws(p + 1);
            return (*p == 0 && saw_v);
        }
        return 0;
    }
}

// ---------------------------------------------------------------- isolated --probe-backend

#ifdef _WIN32
static LONG WINAPI probe_crash_filter(EXCEPTION_POINTERS *ep) {
    (void)ep;
    _exit(127);
}
#endif

static void append_probe_json(JsonBuf *jb, const ProbeStatus *ps) {
    jb_printf(jb, "{\"available\":%s,\"crashed\":%s,\"error\":",
              ps->available ? "true" : "false",
              ps->crashed ? "true" : "false");
    jb_string(jb, ps->error);
    jb_printf(jb, ",\"device_count\":%d}", ps->n_devices);
}

int device_cmd_probe_backend(const char *backend_name, int json_out) {
#ifdef _WIN32
    // EN: Suppress Windows Error Reporting dialogs if a broken ICD faults during probe.
    // RU: Подавляем окна Windows Error Reporting при падении битого ICD во время опроса.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    SetUnhandledExceptionFilter(probe_crash_filter);
#endif
    int bk = device_parse_backend(backend_name);
    if (bk <= 0) {
        if (json_out) {
            printf("{\"v\":1,\"backend\":\"unknown\",\"available\":false,\"error\":\"invalid backend\",\"devices\":[]}\n");
            return 1;
        }
        fprintf(stderr, "invalid --probe-backend value: %s\n", backend_name ? backend_name : "");
        return 1;
    }
    const ComputeBackend *be = device_backend_by_kind((BackendKind)bk);
    if (!be) {
        if (json_out) {
            printf("{\"v\":1,\"backend\":\"%s\",\"available\":false,\"error\":\"unsupported backend\",\"devices\":[]}\n",
                   device_backend_name((BackendKind)bk));
            return 1;
        }
        return 1;
    }
    char diag[256] = "";
    int avail = be->probe(diag, sizeof diag);
    BackendDeviceDesc devs[MAX_PHYS_DEVICES];
    int nd = avail ? be->enumerate(devs, MAX_PHYS_DEVICES) : 0;

    if (json_out) {
        JsonBuf jb;
        jb_init(&jb);
        jb_printf(&jb, "{\"v\":1,\"backend\":");
        jb_string(&jb, be->name);
        jb_printf(&jb, ",\"available\":%s,\"error\":", avail ? "true" : "false");
        jb_string(&jb, diag);
        jb_printf(&jb, ",\"devices\":[");
        for (int i = 0; i < nd; i++) {
            const BackendDeviceDesc *d = &devs[i];
            char uh[33] = "";
            if (d->has_uuid) uuid_to_hex(d->uuid, uh);
            jb_printf(&jb, "%s{\"ordinal\":%d,\"type\":\"%s\",\"name\":",
                      i ? "," : "", d->backend_ordinal, device_kind_name(d->kind));
            jb_string(&jb, d->name);
            jb_printf(&jb, ",\"runtime_ver\":");
            jb_string(&jb, d->runtime_ver);
            jb_printf(&jb, ",\"driver_ver\":");
            jb_string(&jb, d->driver_ver);
            jb_printf(&jb, ",\"vendor_id\":%u,\"global_mem\":%llu,\"max_alloc\":%llu,\"compute_units\":%u,\"flags\":%d",
                      d->vendor_id, (unsigned long long)d->global_mem, (unsigned long long)d->max_alloc, d->compute_units, d->flags);
            jb_printf(&jb, ",\"has_uuid\":%s,\"uuid\":\"%s\"", d->has_uuid ? "true" : "false", uh);
            jb_printf(&jb, ",\"has_pci\":%s,\"pci_domain\":%u,\"pci_bus\":%u,\"pci_device\":%u,\"pci_function\":%u}",
                      d->has_pci ? "true" : "false", d->pci_domain, d->pci_bus, d->pci_device, d->pci_function);
        }
        jb_printf(&jb, "]}");
        if (jb_ok(&jb)) printf("%s\n", jb_text(&jb));
        jb_free(&jb);
    } else {
        printf("%s: available=%d devices=%d%s%s\n", be->name, avail, nd,
               diag[0] ? " error=" : "", diag);
    }
    return 0;
}

typedef struct {
    char exe[4096];
    BackendKind kind;
    ProbeStatus *out;
} ProbeJob;

static void probe_child_fn(void *p, int tid, int nt) {
    (void)nt;
    ProbeJob *jobs = (ProbeJob *)p;
    ProbeJob *pj = &jobs[tid];
    ProbeStatus *ps = pj->out;
    memset(ps, 0, sizeof *ps);
    const char *bname = device_backend_name(pj->kind);
    const char *argv[5] = {pj->exe, "--probe-backend", bname, "--json", NULL};
    size_t buf_cap = 65536;
    char *buf = malloc(buf_cap);
    if (!buf) {
        ps->crashed = 1;
        snprintf(ps->error, sizeof ps->error, "%s probe out of memory", bname);
        return;
    }
    size_t out_len = 0;
    int exit_code = -1;
    int rc = run_child_io(pj->exe, argv, NULL, 0, buf, buf_cap, &out_len, 12000, &exit_code);
    if (rc == -2) {
        ps->crashed = 1;
        snprintf(ps->error, sizeof ps->error, "%s probe timed out", bname);
        free(buf);
        return;
    }
    if (rc == -1) {
        ps->crashed = 1;
        snprintf(ps->error, sizeof ps->error, "%s probe spawn failed", bname);
        free(buf);
        return;
    }
    if (exit_code != 0) {
        ps->crashed = 1;
        snprintf(ps->error, sizeof ps->error, "%s probe crashed (exit %d)", bname, exit_code);
        free(buf);
        return;
    }
    if (!device_parse_probe_json(buf, pj->kind, ps)) {
        ps->crashed = 1;
        snprintf(ps->error, sizeof ps->error, "%s probe returned invalid JSON", bname);
    }
    free(buf);
}

int device_enumerate_all(PhysicalDevice *out, int max, ProbeReport *probes) {
    ProbeReport local_probes;
    ProbeReport *pr = probes ? probes : &local_probes;
    memset(pr, 0, sizeof *pr);

    // 1. Native CPU is always local, fast (<1 ms), and cannot crash on broken GPU ICDs.
    {
        char diag[256] = "";
        pr->cpu.available = g_backend_cpu.probe(diag, sizeof diag);
        if (diag[0]) snprintf(pr->cpu.error, sizeof pr->cpu.error, "%s", diag);
        if (pr->cpu.available)
            pr->cpu.n_devices = g_backend_cpu.enumerate(pr->cpu.devices, MAX_PHYS_DEVICES);
    }

    // 2. Probe CUDA and OpenCL in parallel isolated child processes.
    char self_exe[4096] = "";
    if (exe_path(self_exe, sizeof self_exe) == 0 && self_exe[0]) {
        ProbeJob jobs[2];
        memset(jobs, 0, sizeof jobs);
        snprintf(jobs[0].exe, sizeof jobs[0].exe, "%s", self_exe);
        jobs[0].kind = BACKEND_CUDA;
        jobs[0].out = &pr->cuda;
        snprintf(jobs[1].exe, sizeof jobs[1].exe, "%s", self_exe);
        jobs[1].kind = BACKEND_OPENCL;
        jobs[1].out = &pr->opencl;
        parallel(2, probe_child_fn, jobs);
    } else {
        snprintf(pr->cuda.error, sizeof pr->cuda.error, "cannot resolve executable path for probe");
        snprintf(pr->opencl.error, sizeof pr->opencl.error, "cannot resolve executable path for probe");
    }

    // 3. Merge raw descriptors and deduplicate/sort.
    BackendDeviceDesc raw[MAX_PHYS_DEVICES * 3];
    int n_raw = 0;
    for (int i = 0; i < pr->cuda.n_devices && n_raw < MAX_PHYS_DEVICES * 3; i++)
        raw[n_raw++] = pr->cuda.devices[i];
    for (int i = 0; i < pr->opencl.n_devices && n_raw < MAX_PHYS_DEVICES * 3; i++)
        raw[n_raw++] = pr->opencl.devices[i];
    for (int i = 0; i < pr->cpu.n_devices && n_raw < MAX_PHYS_DEVICES * 3; i++)
        raw[n_raw++] = pr->cpu.devices[i];
    return device_dedup_and_sort(raw, n_raw, out, max);
}

void device_append_list_json(JsonBuf *jb, const PhysicalDevice *devs, int n) {
    jb_printf(jb, "[");
    for (int i = 0; i < n; i++) {
        const PhysicalDevice *pd = &devs[i];
        const char *primary_be = pd->n_backends > 0 ? device_backend_name(pd->backends[0].backend) : "none";
        jb_printf(jb, "%s{\"index\":%d,\"name\":", i ? "," : "", i);
        jb_string(jb, pd->name);
        jb_printf(jb, ",\"version\":");
        jb_string(jb, pd->runtime_ver);
        jb_printf(jb, ",\"driver_ver\":");
        jb_string(jb, pd->driver_ver);
        jb_printf(jb, ",\"compute_units\":%u,\"device_key\":", pd->compute_units);
        jb_string(jb, pd->device_key);
        jb_printf(jb, ",\"lock_file\":");
        jb_string(jb, pd->lock_file);
        jb_printf(jb, ",\"type\":\"%s\",\"backend\":", device_kind_name(pd->kind));
        jb_string(jb, primary_be);
        jb_printf(jb, ",\"backends\":[");
        for (int b = 0; b < pd->n_backends; b++) {
            jb_printf(jb, "%s", b ? "," : "");
            jb_string(jb, device_backend_name(pd->backends[b].backend));
        }
        jb_printf(jb, "],\"vendor_id\":%u,\"global_mem\":%llu,\"recommended_score\":%d,\"warning\":",
                  pd->vendor_id, (unsigned long long)pd->global_mem, pd->recommended_score);
        jb_string(jb, pd->warning);
        jb_printf(jb, "}");
    }
    jb_printf(jb, "]");
}

void device_list_json(const PhysicalDevice *devs, int n, const ProbeReport *probes) {
    JsonBuf jb;
    jb_init(&jb);
    jb_printf(&jb, "{\"v\":1,\"devices\":");
    device_append_list_json(&jb, devs, n);
    if (probes) {
        jb_printf(&jb, ",\"probes\":{\"cuda\":");
        append_probe_json(&jb, &probes->cuda);
        jb_printf(&jb, ",\"opencl\":");
        append_probe_json(&jb, &probes->opencl);
        jb_printf(&jb, ",\"cpu\":");
        append_probe_json(&jb, &probes->cpu);
        jb_printf(&jb, "}");
    }
    jb_printf(&jb, "}");
    if (!jb_ok(&jb)) {
        jb_free(&jb);
        die(tr("out of memory", "не хватает памяти"));
    }
    printf("%s\n", jb_text(&jb));
    jb_free(&jb);
}

int device_find_backend(const PhysicalDevice *pd, BackendKind requested) {
    if (!pd || pd->n_backends <= 0) return -1;
    if (requested == BACKEND_NONE) return 0; // auto -> highest-priority backend
    for (int i = 0; i < pd->n_backends; i++)
        if (pd->backends[i].backend == requested) return i;
    return -1;
}

void backend_gpu_batch_bounds(uint64_t global_mem, uint64_t max_alloc,
                              uint32_t *init_n, uint32_t *max_n) {
    // EN: Each GPU job allocates keys(128) + state(256) + out(32) + pub(32) = 448 B/item
    // EN: (896 B/item double-buffered); largest single buffer is state = 256 B/item.
    // EN: Cap VRAM usage to 25% of global_mem to keep headroom for OS/compositor/driver.
    // RU: Одно задание GPU выделяет keys(128)+state(256)+out(32)+pub(32) = 448 Б/элемент
    // RU: (896 Б/элемент при двойной буферизации); крупнейший буфер state = 256 Б/элемент.
    // RU: Ограничиваем расход VRAM 25% от global_mem ради запаса для ОС/композитора/драйвера.
    uint64_t lim = (1ull << 20);
    if (max_alloc > 0) {
        uint64_t by_alloc = max_alloc / 256ull;
        if (by_alloc < lim) lim = by_alloc;
    }
    if (global_mem > 0) {
        uint64_t by_vram = (global_mem / 4ull) / 896ull;
        if (by_vram < lim) lim = by_vram;
    }
    uint32_t cap = 4096u;
    while (((uint64_t)cap << 1) <= lim && (cap << 1) <= (1u << 20))
        cap <<= 1;
    uint32_t init = 16384u;
    if (init > cap) init = cap;
    if (init_n) *init_n = init;
    if (max_n) *max_n = cap;
}

int device_select_default(const PhysicalDevice *devs, int n,
                          int opt_device, int set_device,
                          BackendKind req_backend, int no_cpu_fallback,
                          int *chosen_out, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!devs || n <= 0 || !chosen_out) {
        if (err && err_cap)
            snprintf(err, err_cap, "%s", tr("no compute device found",
                                            "вычислительные устройства не найдены"));
        return -2;
    }
    int chosen = set_device ? opt_device : 0;
    if (!set_device && req_backend != BACKEND_NONE) {
        int found = -1;
        for (int i = 0; i < n; i++) {
            if (device_find_backend(&devs[i], req_backend) >= 0) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            if (err && err_cap)
                snprintf(err, err_cap,
                         tr("--backend %s is not available on any detected device",
                            "--backend %s недоступен ни на одном обнаруженном устройстве"),
                         device_backend_name(req_backend));
            return -1;
        }
        chosen = found;
    } else if (!set_device && req_backend == BACKEND_NONE && no_cpu_fallback &&
               devs[chosen].kind == DEV_TYPE_CPU) {
        int found_gpu = -1;
        for (int i = 0; i < n; i++) {
            if (devs[i].kind != DEV_TYPE_CPU) {
                found_gpu = i;
                break;
            }
        }
        if (found_gpu < 0) {
            if (err && err_cap)
                snprintf(err, err_cap, "%s",
                         tr("no GPU device available and --no-cpu-fallback was specified",
                            "GPU не найден, а откат на CPU запрещён флагом --no-cpu-fallback"));
            return -2;
        }
        chosen = found_gpu;
    }
    if (chosen < 0 || chosen >= n) {
        if (err && err_cap)
            snprintf(err, err_cap,
                     tr("--device %d: only %d device(s), see --list-devices",
                        "--device %d: доступно устройств: %d, см. --list-devices"),
                     chosen, n);
        return -1;
    }
    if (device_find_backend(&devs[chosen], req_backend) < 0) {
        if (err && err_cap) {
            if (req_backend == BACKEND_NONE)
                snprintf(err, err_cap,
                         tr("no supported backend on device %d (%s)",
                            "нет поддерживаемого бэкенда на устройстве %d (%s)"),
                         chosen, devs[chosen].name);
            else
                snprintf(err, err_cap,
                         tr("--backend %s is not available on device %d (%s)",
                            "--backend %s недоступен на устройстве %d (%s)"),
                         device_backend_name(req_backend), chosen, devs[chosen].name);
        }
        return -1;
    }
    *chosen_out = chosen;
    return 0;
}

int device_select_spec(const PhysicalDevice *devs, int n, const char *spec,
                       int *out_idx, int max, char *err, size_t err_cap) {
    if (err && err_cap) err[0] = 0;
    if (!devs || !out_idx || max <= 0 || !spec || !spec[0]) {
        if (err && err_cap) snprintf(err, err_cap, "empty --devices specification");
        return -1;
    }
    int count = 0;
    if (!strcmp(spec, "all-dgpu") || !strcmp(spec, "all-gpu") || !strcmp(spec, "all")) {
        int want_igpu = !strcmp(spec, "all-gpu") || !strcmp(spec, "all");
        int want_cpu  = !strcmp(spec, "all");
        for (int i = 0; i < n; i++) {
            DeviceKind k = devs[i].kind;
            if (k == DEV_TYPE_DGPU || (want_igpu && k == DEV_TYPE_IGPU) || (want_cpu && k == DEV_TYPE_CPU)) {
                if (count >= max) {
                    if (err && err_cap) snprintf(err, err_cap, "too many selected devices (max %d)", max);
                    return -1;
                }
                out_idx[count++] = i;
            }
        }
        if (count == 0) {
            if (err && err_cap) snprintf(err, err_cap, "--devices %s matched no available device", spec);
            return -1;
        }
        return count;
    }

    const char *p = spec;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (len == 0 || len >= 64) {
            if (err && err_cap) snprintf(err, err_cap, "invalid --devices specification: '%s'", spec);
            return -1;
        }
        char tok[64];
        memcpy(tok, p, len);
        tok[len] = 0;
        int idx = -1;
        if (!strcmp(tok, "cpu")) {
            for (int i = 0; i < n; i++) {
                if (devs[i].kind == DEV_TYPE_CPU) { idx = i; break; }
            }
            if (idx < 0) {
                if (err && err_cap) snprintf(err, err_cap, "--devices: native CPU device is not available");
                return -1;
            }
        } else {
            for (size_t j = 0; j < len; j++) {
                if (tok[j] < '0' || tok[j] > '9') {
                    if (err && err_cap)
                        snprintf(err, err_cap, "--devices: invalid device '%s' (available indices: 0..%d, or 'cpu')",
                                 tok, n > 0 ? n - 1 : 0);
                    return -1;
                }
            }
            uint64_t parsed = 0;
            if (parse_u64(tok, &parsed) != 0 || parsed >= (uint64_t)n) {
                if (err && err_cap)
                    snprintf(err, err_cap, "--devices: invalid device '%s' (available indices: 0..%d, or 'cpu')",
                             tok, n > 0 ? n - 1 : 0);
                return -1;
            }
            idx = (int)parsed;
        }
        for (int k = 0; k < count; k++) {
            if (out_idx[k] == idx ||
                (devs[out_idx[k]].device_key[0] && devs[idx].device_key[0] &&
                 strcmp(devs[out_idx[k]].device_key, devs[idx].device_key) == 0)) {
                if (err && err_cap)
                    snprintf(err, err_cap, "--devices: duplicate device '%s' (index %d)", tok, idx);
                return -1;
            }
        }
        if (count >= max) {
            if (err && err_cap) snprintf(err, err_cap, "too many selected devices (max %d)", max);
            return -1;
        }
        out_idx[count++] = idx;
        if (!comma) break;
        p = comma + 1;
    }
    if (count == 0) {
        if (err && err_cap) snprintf(err, err_cap, "empty --devices specification");
        return -1;
    }
    return count;
}

int device_resolve_live_desc(const PhysicalDevice *pd, BackendKind kind,
                             BackendDeviceDesc *out) {
    const ComputeBackend *be = device_backend_by_kind(kind);
    if (!be || !pd || !out) return 0;
    BackendDeviceDesc live[MAX_PHYS_DEVICES];
    int n = be->enumerate(live, MAX_PHYS_DEVICES);
    if (n <= 0) return 0;

    // 1. Match by non-zero UUID (strongest identity across backends/re-enumeration).
    if (pd->has_uuid && uuid_is_nonzero(pd->uuid)) {
        for (int i = 0; i < n; i++) {
            if (live[i].has_uuid && uuid_is_nonzero(live[i].uuid) &&
                memcmp(live[i].uuid, pd->uuid, 16) == 0) {
                *out = live[i];
                return 1;
            }
        }
    }
    // 2. Match by non-zero PCI BDF.
    if (pd->has_pci && pci_is_nonzero(pd->pci_domain, pd->pci_bus, pd->pci_device, pd->pci_function)) {
        for (int i = 0; i < n; i++) {
            if (live[i].has_pci &&
                pci_is_nonzero(live[i].pci_domain, live[i].pci_bus, live[i].pci_device, live[i].pci_function) &&
                live[i].pci_domain == pd->pci_domain &&
                live[i].pci_bus == pd->pci_bus &&
                live[i].pci_device == pd->pci_device &&
                live[i].pci_function == pd->pci_function) {
                *out = live[i];
                return 1;
            }
        }
    }
    // 3. Fallback match by backend_ordinal AND identity attributes (avoid wrong GPU on reorder).
    int bidx = device_find_backend(pd, kind);
    if (bidx >= 0) {
        const BackendDeviceDesc *want = &pd->backends[bidx];
        for (int i = 0; i < n; i++) {
            if (live[i].backend_ordinal == want->backend_ordinal &&
                live[i].kind == want->kind &&
                live[i].vendor_id == want->vendor_id &&
                live[i].global_mem == want->global_mem &&
                strcmp(live[i].name, want->name) == 0) {
                *out = live[i];
                return 1;
            }
        }
    }
    return 0;
}
