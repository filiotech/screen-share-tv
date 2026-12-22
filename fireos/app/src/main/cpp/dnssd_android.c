// SPDX-License-Identifier: GPL-3.0-or-later
//
// Android DNS-SD backend for the UxPlay protocol library.
//
// UxPlay's lib/dnssd.c keeps the shared state (receiver name, hardware
// address, public key, feature bits) and delegates the actual service
// registration to a backend. On Android the platform responder is reached
// through NsdManager, so this backend builds the TXT records and hands each
// service to the Java layer through dnssd_android_hooks_t.
//
// The TXT keys, values and order follow UxPlay's own backend
// (lib/mdnsd/dnssd_mdnsd.c, LGPL-2.1-or-later, Juho Vähä-Herttua, fduncanh
// and kgbook), so iOS sees the same receiver description as with desktop
// UxPlay.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dnssd.h"
#include "dnssdint.h"
#include "global.h"
#include "utils.h"
#include "dnssd_android.h"

#define TXT_BUFFER_SIZE 1024

typedef struct {
    unsigned char raop_txt[TXT_BUFFER_SIZE];
    int raop_txt_len;
    unsigned char airplay_txt[TXT_BUFFER_SIZE];
    int airplay_txt_len;
    int raop_registered;
    int airplay_registered;
} dnssd_android_t;

static dnssd_android_hooks_t g_hooks;

void dnssd_android_set_hooks(const dnssd_android_hooks_t *hooks) {
    if (hooks) {
        g_hooks = *hooks;
    } else {
        memset(&g_hooks, 0, sizeof(g_hooks));
    }
}

static int txt_add(unsigned char *buf, int *len, const char *key, const char *value) {
    size_t key_len = strlen(key);
    size_t value_len = value ? strlen(value) : 0;
    size_t entry_len = key_len + (value ? 1 + value_len : 0);
    if (entry_len > 255 || (size_t) *len + 1 + entry_len > TXT_BUFFER_SIZE) {
        return -1;
    }
    buf[(*len)++] = (unsigned char) entry_len;
    memcpy(buf + *len, key, key_len);
    *len += (int) key_len;
    if (value) {
        buf[(*len)++] = '=';
        memcpy(buf + *len, value, value_len);
        *len += (int) value_len;
    }
    return 0;
}

static void format_features(const dnssd_t *dnssd, char *out, size_t out_len) {
    snprintf(out, out_len, "0x%X,0x%X", dnssd->features1, dnssd->features2);
}

static int build_raop_txt(dnssd_t *dnssd, dnssd_android_t *priv) {
    char features[32];
    const char *pw = "false";
    const char *sf = RAOP_SF;
    unsigned char *buf = priv->raop_txt;
    int len = 0;
    int err = 0;

    format_features(dnssd, features, sizeof(features));
    if (dnssd->pin_pw == 1) {
        pw = "true";
        sf = "0x8c";
    } else if (dnssd->pin_pw == 2 || dnssd->pin_pw == 3) {
        pw = "true";
        sf = "0x84";
    }

    err |= txt_add(buf, &len, "ch", RAOP_CH);
    err |= txt_add(buf, &len, "cn", RAOP_CN);
    err |= txt_add(buf, &len, "da", RAOP_DA);
    err |= txt_add(buf, &len, "et", RAOP_ET);
    err |= txt_add(buf, &len, "vv", RAOP_VV);
    err |= txt_add(buf, &len, "ft", features);
    err |= txt_add(buf, &len, "am", GLOBAL_MODEL);
    err |= txt_add(buf, &len, "md", RAOP_MD);
    err |= txt_add(buf, &len, "rhd", RAOP_RHD);
    err |= txt_add(buf, &len, "pw", pw);
    err |= txt_add(buf, &len, "sr", RAOP_SR);
    err |= txt_add(buf, &len, "ss", RAOP_SS);
    err |= txt_add(buf, &len, "sv", RAOP_SV);
    err |= txt_add(buf, &len, "tp", RAOP_TP);
    err |= txt_add(buf, &len, "txtvers", RAOP_TXTVERS);
    err |= txt_add(buf, &len, "sf", sf);
    err |= txt_add(buf, &len, "vs", RAOP_VS);
    err |= txt_add(buf, &len, "vn", RAOP_VN);
    if (dnssd->pk) {
        err |= txt_add(buf, &len, "pk", dnssd->pk);
    }
    priv->raop_txt_len = err ? 0 : len;
    return err ? -1 : 0;
}

static int build_airplay_txt(dnssd_t *dnssd, dnssd_android_t *priv) {
    char features[32];
    char device_id[64];
    unsigned char *buf = priv->airplay_txt;
    int len = 0;
    int err = 0;

    format_features(dnssd, features, sizeof(features));
    if (utils_hwaddr_airplay(device_id, sizeof(device_id), dnssd->hw_addr, dnssd->hw_addr_len) < 0) {
        return -1;
    }

    err |= txt_add(buf, &len, "deviceid", device_id);
    err |= txt_add(buf, &len, "features", features);
    err |= txt_add(buf, &len, "pw", dnssd->pin_pw ? "true" : "false");
    err |= txt_add(buf, &len, "flags", "0x4");
    err |= txt_add(buf, &len, "model", GLOBAL_MODEL);
    if (dnssd->pk) {
        err |= txt_add(buf, &len, "pk", dnssd->pk);
    }
    err |= txt_add(buf, &len, "pi", AIRPLAY_PI);
    err |= txt_add(buf, &len, "srcvers", AIRPLAY_SRCVERS);
    err |= txt_add(buf, &len, "vv", AIRPLAY_VV);
    priv->airplay_txt_len = err ? 0 : len;
    return err ? -1 : 0;
}

/* ---- Backend interface expected by UxPlay's lib/dnssd.c ---- */

void *dnssd_private_init(dnssd_t *dnssd_public, int *error) {
    (void) dnssd_public;
    dnssd_android_t *priv = calloc(1, sizeof(dnssd_android_t));
    if (error) {
        *error = priv ? DNSSD_ERROR_NOERROR : DNSSD_ERROR_OUTOFMEM;
    }
    return priv;
}

void dnssd_private_destroy(void *dnssd_private) {
    free(dnssd_private);
}

void dnssd_error_text(int *error, const char *appname) {
    if (error) {
        fprintf(stderr, "%s: DNS-SD error %d\n", appname ? appname : "dnssd", *error);
    }
}

int dnssd_register_raop(dnssd_t *dnssd, unsigned short port) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    char hw_addr[64];
    char instance[320];
    int ret;

    if (!priv || !g_hooks.register_service) {
        return -1;
    }
    if (build_raop_txt(dnssd, priv) < 0) {
        return -1;
    }
    if (utils_hwaddr_raop(hw_addr, sizeof(hw_addr), dnssd->hw_addr, dnssd->hw_addr_len) < 0) {
        return -1;
    }
    snprintf(instance, sizeof(instance), "%s@%.*s", hw_addr, dnssd->name_len, dnssd->name);
    ret = g_hooks.register_service(g_hooks.cls, DNSSD_SERVICE_RAOP, instance, "_raop._tcp",
                                   port, priv->raop_txt, priv->raop_txt_len);
    priv->raop_registered = (ret == 0);
    return ret;
}

int dnssd_register_airplay(dnssd_t *dnssd, unsigned short port) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    char instance[256];
    int ret;

    if (!priv || !g_hooks.register_service) {
        return -1;
    }
    if (build_airplay_txt(dnssd, priv) < 0) {
        return -1;
    }
    snprintf(instance, sizeof(instance), "%.*s", dnssd->name_len, dnssd->name);
    ret = g_hooks.register_service(g_hooks.cls, DNSSD_SERVICE_AIRPLAY, instance, "_airplay._tcp",
                                   port, priv->airplay_txt, priv->airplay_txt_len);
    priv->airplay_registered = (ret == 0);
    return ret;
}

void dnssd_unregister_raop(dnssd_t *dnssd) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    if (priv && priv->raop_registered && g_hooks.unregister_service) {
        g_hooks.unregister_service(g_hooks.cls, DNSSD_SERVICE_RAOP);
    }
    if (priv) {
        priv->raop_registered = 0;
    }
}

void dnssd_unregister_airplay(dnssd_t *dnssd) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    if (priv && priv->airplay_registered && g_hooks.unregister_service) {
        g_hooks.unregister_service(g_hooks.cls, DNSSD_SERVICE_AIRPLAY);
    }
    if (priv) {
        priv->airplay_registered = 0;
    }
}

/* The /info handler asks for these; build them on demand if needed. */
const char *dnssd_get_raop_txt(dnssd_t *dnssd, int *length) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    if (!priv || (priv->raop_txt_len == 0 && build_raop_txt(dnssd, priv) < 0)) {
        if (length) *length = 0;
        return NULL;
    }
    if (length) *length = priv->raop_txt_len;
    return (const char *) priv->raop_txt;
}

const char *dnssd_get_airplay_txt(dnssd_t *dnssd, int *length) {
    dnssd_android_t *priv = dnssd ? (dnssd_android_t *) dnssd->dnssd_private : NULL;
    if (!priv || (priv->airplay_txt_len == 0 && build_airplay_txt(dnssd, priv) < 0)) {
        if (length) *length = 0;
        return NULL;
    }
    if (length) *length = priv->airplay_txt_len;
    return (const char *) priv->airplay_txt;
}

/* Socket based event loops are a dns_sd.h concept; NsdManager has none. */
int dnssd_get_service_fd(dnssd_t *dnssd, int service) {
    (void) dnssd;
    (void) service;
    return -1;
}

int dnssd_process_service(dnssd_t *dnssd, int service) {
    (void) dnssd;
    (void) service;
    return -1;
}
