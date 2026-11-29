#include "ranking/dwc_ranksession.h"

#include <base/dwc_ghttp.h>
#include <base/dwc_memfunc.h>
#include <nitro.h>
#include <string.h>

typedef struct RankingSession {
    DWCiRankingSessionState state;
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
} RankingSession;

static RankingSession g_session = {
    .state = DWCi_RANKING_SESSION_STATE_INITIAL
};

static const char *DWCi_RANKING_URL_BASE = NULL;

static int s_local_seed;

static u32 b64size(u32 len)
{
    u32 i = !!(len % 3);
    return (len / 3 + i) * 4;
}

static void DWCi_RankingSessionProgressCallback(DWCGHTTPState state, const char *buf, int len, int bytesReceived, int totalSize, void *param)
{
    return;
}

static void DWCi_RankingSessionCompleteCallback(const char *buf, int len, DWCGHTTPResult result, void *param)
{
    char tmpbuf[52];

    g_session.reqid = -1;

    if (g_session.state == DWCi_RANKING_SESSION_STATE_ERROR) {
        return;
    }

    if (result == DWC_GHTTP_SUCCESS) {
        switch (g_session.state) {
        case DWCi_RANKING_SESSION_STATE_GETTING_TOKEN:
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
                g_session.state = DWCi_RANKING_SESSION_STATE_GOT_TOKEN;
            } else {
                g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
            }

            DWC_Free(DWC_ALLOCTYPE_AUTH, buf, 0);
            break;
        case DWCi_RANKING_SESSION_STATE_SENDING_DATA:
            if (strncmp(buf, "error:", strlen("error:")) == 0) {
                DWC_Free(DWC_ALLOCTYPE_AUTH, buf, 0);
                g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
                break;
            }

            if (g_session.resbuf != NULL) {
                DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.resbuf, 0);
            }

            g_session.resbuf = buf;
            g_session.resbuflen = len;
            g_session.state = DWCi_RANKING_SESSION_STATE_COMPLETED;
            break;
        default:
            break;
        }
    } else {
        g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
    }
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

static DWCiRankingSessionResult DWCi_RankingSessionEncrypt(u8 *outbuf, u8 *header, u32 headerlen, u8 *srcbuf, u32 srclen)
{
    u8 *tmpbuf;
    u32 sum = 0;
    int i;

    tmpbuf = DWC_Alloc(DWC_ALLOCTYPE_AUTH, srclen + headerlen + 4);
    if (tmpbuf == NULL) {
        return DWCi_RANKING_SESSION_ERROR_NOMEMORY;
    }

    for (i = 0; i < headerlen; i++) {
        tmpbuf[i + 4] = header[i];
    }

    for (i = 0; i < srclen; i++) {
        tmpbuf[headerlen + i + 4] = srcbuf[i];
    }

    for (i = 0; i < srclen + headerlen; i++) {
        sum += tmpbuf[i + 4];
    }

    my_randinit(sum);
    for (i = 0; i < srclen + headerlen; i++) {
        tmpbuf[i + 4] ^= my_rand();
    }

    sum ^= g_session.key4;
    tmpbuf[0] = sum >> 24;
    tmpbuf[1] = sum >> 16;
    tmpbuf[2] = sum >> 8;
    tmpbuf[3] = sum;
    B64Encode(tmpbuf, outbuf, srclen + headerlen + 4, 2);
    DWC_Free(DWC_ALLOCTYPE_AUTH, tmpbuf, 0);
    outbuf[b64size(srclen + headerlen + 4)] = '\0';
    return DWCi_RANKING_SESSION_SUCCESS;
}

void DWCi_RankingSessionInitialize(BOOL releaseserver)
{
    g_session.reqid = -1;
    g_session.request = NULL;
    g_session.hash = NULL;
    g_session.data = NULL;
    g_session.resbuf = NULL;
    g_session.resbuflen = 0;

    if (releaseserver) {
        DWCi_RANKING_URL_BASE = "http://gamestats2.gs.nintendowifi.net/";
    } else {
        DWCi_RANKING_URL_BASE = "http://sdkdev.gamespy.com/games/";
    }

    DWC_InitGHTTP(NULL);
    g_session.state = DWCi_RANKING_SESSION_STATE_INITIALIZED;
}

DWCiRankingSessionState DWCi_RankingSessionProcess(void)
{
    BOOL result;

    switch (g_session.state) {
    case DWCi_RANKING_SESSION_STATE_CANCELED:
        break;
    case DWCi_RANKING_SESSION_STATE_ERROR:
        break;
    case DWCi_RANKING_SESSION_STATE_INITIAL:
    case DWCi_RANKING_SESSION_STATE_INITIALIZED:
        break;
    case DWCi_RANKING_SESSION_STATE_REQUEST:
        g_session.reqid = DWC_GetGHTTPDataEx(g_session.request, 0, FALSE, DWCi_RankingSessionProgressCallback, DWCi_RankingSessionCompleteCallback, NULL);
        if (g_session.reqid >= 0) {
            g_session.state = DWCi_RANKING_SESSION_STATE_GETTING_TOKEN;
        } else {
            g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
        }
        break;
    case DWCi_RANKING_SESSION_STATE_GETTING_TOKEN:
        result = DWC_ProcessGHTTP();
        if (!result) {
            g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
        }
        break;
    case DWCi_RANKING_SESSION_STATE_GOT_TOKEN:
        g_session.reqid = DWC_GetGHTTPDataEx(g_session.request, 0, FALSE, DWCi_RankingSessionProgressCallback, DWCi_RankingSessionCompleteCallback, NULL);
        if (g_session.reqid >= 0) {
            g_session.state = DWCi_RANKING_SESSION_STATE_SENDING_DATA;
        } else {
            g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
        }
        break;
    case DWCi_RANKING_SESSION_STATE_SENDING_DATA:
        result = DWC_ProcessGHTTP();
        if (!result) {
            g_session.state = DWCi_RANKING_SESSION_STATE_ERROR;
        }
        break;
    case DWCi_RANKING_SESSION_STATE_COMPLETED:
    default:
        break;
    }

    return g_session.state;
}

void DWCi_RankingSessionCancel(void)
{
    if (g_session.reqid >= 0) {
        DWC_CancelGHTTPRequest(g_session.reqid);
    }

    g_session.state = DWCi_RANKING_SESSION_STATE_CANCELED;
}

void DWCi_RankingSessionShutdown(void)
{
    if (g_session.request != NULL) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.request, 0);
        g_session.request = NULL;
    }

    if (g_session.resbuf != NULL) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.resbuf, 0);
        g_session.resbuflen = 0;
        g_session.resbuf = NULL;
    }

    DWC_ShutdownGHTTP();
    g_session.state = DWCi_RANKING_SESSION_STATE_INITIAL;
}

void *DWCi_RankingSessionGetResponse(u32 *size)
{
    *size = g_session.resbuflen;
    return g_session.resbuf;
}

DWCiRankingSessionResult DWCi_RankingSessionPutAsync(u32 category, s32 pid, DWCRnkRegion region, s32 score, void *data, u32 size)
{
    struct {
        s32 pid;
        u32 region;
        u32 category;
        s32 score;
        u32 size;
    } putheader;
    char buf[16];
    DWCiRankingSessionResult res;

    if (g_session.validated != TRUE) {
        return DWCi_RANKING_SESSION_ERROR_INVALID_KEY;
    }

    if (g_session.request != NULL) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.request, 0);
        g_session.request = NULL;
    }

    g_session.request = DWC_Alloc(
        DWC_ALLOCTYPE_AUTH,
        strlen(DWCi_RANKING_URL_BASE)
            + strlen(g_session.gamename)
            + strlen("/web/client/put.asp")
            + strlen("?pid=") + strlen(itoa(pid, buf, 10))
            + strlen("&hash=") + strlen("0000000000000000000000000000000000000000")
            + strlen("&data=") + b64size(size + 24) + 1);

    if (g_session.request == NULL) {
        return DWCi_RANKING_SESSION_ERROR_NOMEMORY;
    }

    sprintf(g_session.request, "%s%s%s?pid=%d&hash=%s&data=", DWCi_RANKING_URL_BASE, g_session.gamename, "/web/client/put.asp", pid, "0000000000000000000000000000000000000000", "");

    g_session.data = g_session.request + strlen(g_session.request);
    g_session.hash = g_session.data - strlen("&data=") - strlen("0000000000000000000000000000000000000000");

    putheader.pid = pid;
    putheader.region = region;
    putheader.category = category;
    putheader.score = score;
    putheader.size = size;

    res = DWCi_RankingSessionEncrypt(g_session.data, (u8 *)&putheader, sizeof(putheader), data, size);
    if (res == DWCi_RANKING_SESSION_ERROR_NOMEMORY) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.request, 0);
        g_session.request = NULL;
        return DWCi_RANKING_SESSION_ERROR_NOMEMORY;
    }

    g_session.hash[-strlen("&hash=")] = '\0';
    g_session.state = DWCi_RANKING_SESSION_STATE_REQUEST;

    return DWCi_RANKING_SESSION_SUCCESS;
}

DWCiRankingSessionResult DWCi_RankingSessionGetAsync(DWCRnkGetMode mode, u32 category, s32 pid, DWCRnkRegion region, DWCRnkGetParam *param)
{
    struct {
        s32 pid;
        u32 region;
        u32 category;
        u32 mode;
        u32 size;
    } getheader;
    char buf[16];
    DWCiRankingSessionResult res;

    if (g_session.validated != TRUE) {
        return DWCi_RANKING_SESSION_ERROR_INVALID_KEY;
    }

    if (g_session.request != NULL) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.request, 0);
        g_session.request = NULL;
    }

    g_session.request = DWC_Alloc(
        DWC_ALLOCTYPE_AUTH,
        strlen(DWCi_RANKING_URL_BASE)
            + strlen(g_session.gamename)
            + strlen("/web/client/get.asp")
            + strlen("?pid=") + strlen(itoa(pid, buf, 10))
            + strlen("&hash=") + strlen("0000000000000000000000000000000000000000")
            + strlen("&data=") + b64size(param->size + 24) + 1);

    if (g_session.request == NULL) {
        return DWCi_RANKING_SESSION_ERROR_NOMEMORY;
    }

    sprintf(g_session.request, "%s%s%s?pid=%d&hash=%s&data=", DWCi_RANKING_URL_BASE, g_session.gamename, "/web/client/get.asp", pid, "0000000000000000000000000000000000000000", "");

    g_session.data = g_session.request + strlen(g_session.request);
    g_session.hash = g_session.data - strlen("&data=") - strlen("0000000000000000000000000000000000000000");

    getheader.pid = pid;
    getheader.region = region;
    getheader.category = category;
    getheader.mode = mode;
    getheader.size = param->size;

    res = DWCi_RankingSessionEncrypt(g_session.data, (u8 *)&getheader, sizeof(getheader), (u8 *)&param->data, param->size);
    if (res == DWCi_RANKING_SESSION_ERROR_NOMEMORY) {
        DWC_Free(DWC_ALLOCTYPE_AUTH, g_session.request, 0);
        g_session.request = NULL;
        return DWCi_RANKING_SESSION_ERROR_NOMEMORY;
    }

    g_session.hash[-strlen("&hash=")] = '\0';
    g_session.state = DWCi_RANKING_SESSION_STATE_REQUEST;

    return DWCi_RANKING_SESSION_SUCCESS;
}

BOOL DWCi_RankingValidateKey(const char *gamename, const char *secretkey, u32 key1, u32 key2, u32 key3, u32 key4)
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

    memcpy(g_session.gamename, gamename, 32);
    memcpy(g_session.secretkey, secretkey, 20);
    g_session.key1 = key1;
    g_session.key2 = key2;
    g_session.key3 = key3;
    g_session.key4 = key4;
    g_session.validated = TRUE;

    return TRUE;
}
