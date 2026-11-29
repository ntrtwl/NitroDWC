#include "enc/dwc_encsession.h"

#include <base/dwc_error.h>
#include <base/dwc_ghttp.h>
#include <base/dwc_memfunc.h>
#include <nitro.h>
#include <string.h>

typedef struct EncSession {
    DWCiEncSessionState state;
    BOOL isinitialized;
    int reqid;
    BOOL validated;
    char gamename[32];
    char secretkey[20];
    u32 key1;
    u32 key2;
    u32 key3;
    u32 key4;
    char *request;
    char *hash;
    char *data;
    void *resbuf;
    u32 resbuflen;
    void *decodedbuf;
    u32 decodedbuflen;
    DWCiEncSessionValidateCallback callback;
    char lastHash[41];
} EncSession;

static const char *DWCi_ENC_URL_BASE = NULL;

static EncSession g_session = {
    .state = DWCi_ENC_SESSION_STATE_INITIAL
};

static int s_local_seed;

static void DWCi_EncSessionTrySetError(void);

static u32 b64size(u32 len)
{
    u32 i = !!(len % 3);
    return (len / 3 + i) * 4;
}

static void my_randinit(u32 seed)
{
    s_local_seed = seed | (seed << 16);
}

static u8 my_rand(void)
{
    s_local_seed = (g_session.key1 * s_local_seed + g_session.key2) % g_session.key3;
    return s_local_seed >> 16;
}

static BOOL DWCi_EncValidateKey(const char *gamename, const char *secretkey, u32 key1, u32 key2, u32 key3, u32 key4)
{
    int i;
    int bitcount;

    g_session.validated = FALSE;

    if (strlen(gamename) >= 32) {
        return FALSE;
    }
    if (strlen(secretkey) != 20) {
        return FALSE;
    }
    if (((key1 - 5) & 7) != 0) {
        return FALSE;
    }
    if ((key2 & 1) == 0) {
        return FALSE;
    }

    for (bitcount = 0, i = 0; i < 32; i++) {
        if (((key3 >> i) & 1) == 1) {
            bitcount++;
        }
    }

    if (bitcount != 1) {
        return FALSE;
    }

    strncpy(g_session.gamename, gamename, 32);
    memcpy(g_session.secretkey, secretkey, 20);
    g_session.key1 = key1;
    g_session.key2 = key2;
    g_session.key3 = key3;
    g_session.key4 = key4;
    g_session.validated = TRUE;

    return TRUE;
}

static BOOL DWCi_EncSessionValidateResponse(char *buf, int len)
{
    char hashhex[41];
    u8 hash[20];
    const char hextbl[] = "0123456789abcdef";

    if (len <= 40) {
        return FALSE;
    }

    u8 *tmpbuf = DWC_Alloc(DWC_ALLOCTYPE_ENC, b64size(len - 40) + 41);
    if (tmpbuf == NULL) {
        return FALSE;
    }

    memcpy(tmpbuf, g_session.secretkey, 20);

    B64Encode(buf, tmpbuf + 20, (u32)(len - 40), 2);

    memcpy(tmpbuf + 20 + b64size(len - 40), g_session.secretkey, 20);

    MATH_CalcSHA1(hash, tmpbuf, b64size(len - 40) + 40);
    DWC_Free(DWC_ALLOCTYPE_ENC, tmpbuf, 0);

    for (int i = 0; i < 20; i++) {
        hashhex[i * 2] = hextbl[hash[i] >> 4];
        hashhex[i * 2 + 1] = hextbl[hash[i] & 0xF];
    }

    hashhex[40] = '\0';
    if (strncmp(buf + (len - 40), hashhex, 40) != 0) {
        return FALSE;
    }

    g_session.decodedbuf = buf;
    g_session.decodedbuflen = len - 40;
    return TRUE;
}

static void DWCi_EncSessionProgressCallback(DWCGHTTPState state, const char *buf, int len, int bytesReceived, int totalSize, void *param)
{
    return;
}

static void DWCi_EncSessionCompleteCallback(const char *buf, int len, DWCGHTTPResult result, void *param)
{
    char tmpbuf[52];

    g_session.reqid = -1;

    if (g_session.state == DWCi_ENC_SESSION_STATE_ERROR) {
        return;
    }

    if (result == DWC_GHTTP_SUCCESS) {
        switch (g_session.state) {
        case DWCi_ENC_SESSION_STATE_GETTING_TOKEN:
            if (len == 32) {
                u8 *hash = g_session.hash + 20;
                const char hextbl[] = "0123456789abcdef";

                memcpy(tmpbuf, g_session.secretkey, 20);
                memcpy(tmpbuf + 20, buf, 32);
                MATH_CalcSHA1(hash, tmpbuf, 52);

                for (int i = 0; i < 20; i++) {
                    g_session.hash[i * 2] = hextbl[hash[i] >> 4];
                    g_session.hash[i * 2 + 1] = hextbl[hash[i] & 0xF];
                }

                g_session.hash[-strlen("&hash=")] = '&';
                strncpy(g_session.lastHash, g_session.hash, 41);
                g_session.state = DWCi_ENC_SESSION_STATE_GOT_TOKEN;
            } else {
                DWCi_EncSessionTrySetError();
            }

            DWCi_GsFree(buf);
            break;
        case DWCi_ENC_SESSION_STATE_SENDING_DATA:
            if (strncmp(buf, "error:", strlen("error:")) == 0) {
                DWCi_GsFree(buf);
                DWCi_EncSessionTrySetError();
                break;
            }

            if (g_session.resbuf != NULL) {
                DWCi_GsFree(g_session.resbuf);
                g_session.resbuf = NULL;
            }

            if (!DWCi_EncSessionValidateResponse(buf, len)) {
                DWCi_GsFree(buf);
                DWCi_EncSessionTrySetError();
                break;
            }

            if (g_session.callback != NULL && !g_session.callback(buf, len)) {
                DWCi_GsFree(buf);
                DWCi_EncSessionTrySetError();
                break;
            }

            g_session.resbuf = buf;
            g_session.resbuflen = len;
            g_session.state = DWCi_ENC_SESSION_STATE_COMPLETED;
            break;
        default:
            break;
        }
    } else {
        DWCi_EncSessionTrySetError();
    }
}

static DWCiEncSessionResult DWCi_EncSessionEncrypt(u8 *outbuf, u8 *header, u32 headerlen, u8 *srcbuf, u32 srclen)
{
    u8 *tmpbuf;
    u32 sum = 0;
    int i;

    tmpbuf = DWC_Alloc(DWC_ALLOCTYPE_ENC, srclen + headerlen + 4);
    if (tmpbuf == NULL) {
        return DWCi_ENC_SESSION_ERROR_NOMEMORY;
    }

    for (i = 0; i < (int)headerlen; i++) {
        tmpbuf[i + 4] = header[i];
    }

    for (i = 0; i < (int)srclen; i++) {
        tmpbuf[headerlen + i + 4] = srcbuf[i];
    }

    for (i = 0; i < (int)(srclen + headerlen); i++) {
        sum += tmpbuf[i + 4];
    }

    my_randinit(sum);
    for (i = 0; i < (int)(srclen + headerlen); i++) {
        tmpbuf[i + 4] ^= my_rand();
    }

    sum ^= g_session.key4;
    tmpbuf[0] = sum >> 24;
    tmpbuf[1] = sum >> 16;
    tmpbuf[2] = sum >> 8;
    tmpbuf[3] = sum;
    B64Encode(tmpbuf, outbuf, srclen + headerlen + 4, 2);
    DWC_Free(DWC_ALLOCTYPE_ENC, tmpbuf, 0);
    outbuf[b64size(srclen + headerlen + 4)] = '\0';
    return DWCi_ENC_SESSION_SUCCESS;
}

void DWCi_EncSessionInitialize(DWCiEncServer server, const char *initdata)
{
    char secretkey[21];
    char buf[9];

    memset(buf, 0, 9);
    g_session.reqid = -1;
    g_session.request = NULL;
    g_session.hash = NULL;
    g_session.data = NULL;
    g_session.resbuf = NULL;
    g_session.resbuflen = 0;

    switch (server) {
    case DWCi_ENC_SERVER_RELEASE:
        DWCi_ENC_URL_BASE = "http://gamestats2.gs.nintendowifi.net/";
        break;
    case DWCi_ENC_SERVER_DEBUG:
        DWCi_ENC_URL_BASE = "http://sdkdev.gamespy.com/games/";
        break;
    case DWCi_ENC_SERVER_TEST:
        DWCi_ENC_URL_BASE = "http://ishikawa.servebeer.com/games/";
        break;
    }

    const char *ptr = initdata;
    strncpy(secretkey, ptr, 20);
    secretkey[20] = '\0';
    u32 randkey_1 = strtoul(strncpy(buf, ptr + 20, 8), NULL, 16);
    u32 randkey_2 = strtoul(strncpy(buf, ptr + 28, 8), NULL, 16);
    u32 randkey_3 = strtoul(strncpy(buf, ptr + 36, 8), NULL, 16);
    u32 randkey_4 = strtoul(strncpy(buf, ptr + 44, 8), NULL, 16);
    DWCi_EncValidateKey(ptr + 52, secretkey, randkey_1, randkey_2, randkey_3, randkey_4);
    DWC_InitGHTTP(NULL);
    g_session.state = DWCi_ENC_SESSION_STATE_INITIALIZED;
    g_session.isinitialized = TRUE;
}

static void DWCi_EncSessionTrySetError(void)
{
    if (!DWCi_IsError()) {
        DWCi_SetError(DWC_ERROR_NETWORK, DWC_ECODE_SEQ_ETC + DWC_ECODE_TYPE_DATA);
    }

    g_session.state = DWCi_ENC_SESSION_STATE_ERROR;
}

DWCiEncSessionState DWCi_EncSessionProcess(void)
{
    BOOL result;

    switch (g_session.state) {
    case DWCi_ENC_SESSION_STATE_CANCELED:
        break;
    case DWCi_ENC_SESSION_STATE_ERROR:
        DWCi_EncSessionTrySetError();
        break;
    case DWCi_ENC_SESSION_STATE_INITIAL:
    case DWCi_ENC_SESSION_STATE_INITIALIZED:
        break;
    case DWCi_ENC_SESSION_STATE_REQUEST:
        g_session.reqid = DWC_GetGHTTPDataEx(g_session.request, 0, FALSE, DWCi_EncSessionProgressCallback, DWCi_EncSessionCompleteCallback, NULL);
        if (g_session.reqid >= 0) {
            g_session.state = DWCi_ENC_SESSION_STATE_GETTING_TOKEN;
        } else {
            DWCi_EncSessionTrySetError();
        }
        break;
    case DWCi_ENC_SESSION_STATE_GETTING_TOKEN:
        result = DWC_ProcessGHTTP();
        if (!result) {
            DWCi_EncSessionTrySetError();
        }
        break;
    case DWCi_ENC_SESSION_STATE_GOT_TOKEN:
        g_session.reqid = DWC_GetGHTTPDataEx(g_session.request, 0, FALSE, DWCi_EncSessionProgressCallback, DWCi_EncSessionCompleteCallback, NULL);
        if (g_session.reqid >= 0) {
            g_session.state = DWCi_ENC_SESSION_STATE_SENDING_DATA;
        } else {
            DWCi_EncSessionTrySetError();
        }
        break;
    case DWCi_ENC_SESSION_STATE_SENDING_DATA:
        result = DWC_ProcessGHTTP();
        if (!result) {
            DWCi_EncSessionTrySetError();
        }
        break;
    case DWCi_ENC_SESSION_STATE_COMPLETED:
    default:
        break;
    }

    return g_session.state;
}

void DWCi_EncSessionCancel(void)
{
    if (g_session.reqid >= 0) {
        DWC_CancelGHTTPRequest(g_session.reqid);
    }

    g_session.state = DWCi_ENC_SESSION_STATE_CANCELED;
}

void DWCi_EncSessionShutdown(void)
{
    if (g_session.request != NULL) {
        DWC_Free(DWC_ALLOCTYPE_ENC, g_session.request, 0);
        g_session.request = NULL;
    }

    if (g_session.resbuf != NULL) {
        DWCi_GsFree(g_session.resbuf);
        g_session.resbuflen = 0;
        g_session.resbuf = NULL;
    }

    DWC_ShutdownGHTTP();
    g_session.state = DWCi_ENC_SESSION_STATE_INITIAL;
    g_session.isinitialized = FALSE;
}

void *DWCi_EncSessionGetResponse(u32 *size)
{
    *size = g_session.decodedbuflen;
    return g_session.decodedbuf;
}

static DWCiEncSessionResult DWCi_EncSessionGetPrivateAsync(const char *url, s32 pid, void *data, u32 size, DWCiEncSessionValidateCallback cb, BOOL reuseHash)
{
    struct {
        s32 pid;
        u32 size;
    } getheader;
    char buf[16];

    if (g_session.validated != TRUE) {
        return DWCi_ENC_SESSION_ERROR_INVALID_KEY;
    }

    if (g_session.request != NULL) {
        DWC_Free(DWC_ALLOCTYPE_ENC, g_session.request, 0);
        g_session.request = NULL;
    }

    g_session.request = DWC_Alloc(
        DWC_ALLOCTYPE_ENC,
        strlen(DWCi_ENC_URL_BASE)
            + strlen(g_session.gamename)
            + strlen(url)
            + strlen("?pid=") + snprintf(buf, 16, "%d", pid)
            + strlen("&hash=") + 40
            + strlen("&data=") + b64size(size + 12) + 1);

    if (g_session.request == NULL) {
        return DWCi_ENC_SESSION_ERROR_NOMEMORY;
    }

    sprintf(g_session.request, "%s%s%s?pid=%d&hash=%s&data=", DWCi_ENC_URL_BASE, g_session.gamename, url, pid, "0000000000000000000000000000000000000000", "");

    g_session.data = g_session.request + strlen(g_session.request);
    g_session.hash = g_session.data - strlen("&data=") - 40;

    getheader.pid = pid;
    getheader.size = size;
    DWCiEncSessionResult res = DWCi_EncSessionEncrypt(g_session.data, (u8 *)&getheader, sizeof(getheader), data, size);
    if (res == DWCi_ENC_SESSION_ERROR_NOMEMORY) {
        DWC_Free(DWC_ALLOCTYPE_ENC, g_session.request, 0);
        g_session.request = NULL;
        return DWCi_ENC_SESSION_ERROR_NOMEMORY;
    }

    if (reuseHash) {
        memcpy(g_session.hash, g_session.lastHash, 40);
        g_session.state = DWCi_ENC_SESSION_STATE_GOT_TOKEN;
    } else {
        g_session.hash[-strlen("&hash=")] = '\0';
        g_session.state = DWCi_ENC_SESSION_STATE_REQUEST;
    }

    g_session.callback = cb;
    return DWCi_ENC_SESSION_SUCCESS;
}

DWCiEncSessionResult DWCi_EncSessionGetAsync(const char *url, s32 pid, void *data, u32 size, DWCiEncSessionValidateCallback cb)
{
    return DWCi_EncSessionGetPrivateAsync(url, pid, data, size, cb, FALSE);
}

DWCiEncSessionResult DWCi_EncSessionGetReuseHashAsync(const char *url, s32 pid, void *data, u32 size, DWCiEncSessionValidateCallback cb)
{
    return DWCi_EncSessionGetPrivateAsync(url, pid, data, size, cb, TRUE);
}
