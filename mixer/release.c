// One read-only public endpoint. Leave certificate and host validation enabled,
// disallow redirects and never pass an installer or external URL to the shell.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdatomic.h>

static _Atomic int closing;

void orvia_release_cancel(void) { atomic_store(&closing, 1); }

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

uint32_t orvia_release_get(char *buf, size_t cap) {
    ULONGLONG until = GetTickCount64()+10000;
    HINTERNET session = WinHttpOpen(L"Orvia", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return 0;
    HINTERNET server = NULL, request = NULL;
    DWORD status = 0, length = sizeof(status);
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetTimeouts(session, 2500, 2500, 2500, 2500)) goto done;
    server = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!server) goto done;
    request = WinHttpOpenRequest(server, L"GET", L"/repos/orvia-audio/orvia/releases/latest", NULL,
                                 WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request || !WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) ||
        !WinHttpSendRequest(request, NULL, 0, NULL, 0, 0, 0) || !WinHttpReceiveResponse(request, NULL) ||
        !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX)) goto done;
    if (status == 200) {
        size_t at = 0;
        while (at < cap && !atomic_load(&closing) && GetTickCount64() <= until) {
            DWORD n = 0;
            if (!WinHttpReadData(request, buf+at, (DWORD)(cap-at), &n)) break;
            if (n == 0) goto done;
            at += n;
        }
        status = 0;
    }
done:
    if (request) WinHttpCloseHandle(request);
    if (server) WinHttpCloseHandle(server);
    WinHttpCloseHandle(session);
    return status;
}
#else
#include <curl/curl.h>

typedef struct { char *data; size_t at, cap; } Reply;
static size_t receive(char *bytes, size_t size, size_t count, void *context) {
    Reply *r = context;
    if (size == 0 || count > (r->cap-r->at)/size || atomic_load(&closing)) return 0;
    memcpy(r->data+r->at, bytes, size*count);
    r->at += size*count;
    return size*count;
}
static int cancelled(void *data, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    return atomic_load(&closing);
}

uint32_t orvia_release_get(char *buf, size_t cap) {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) return 0;
    CURL *c = curl_easy_init();
    long status = 0;
    if (c) {
        Reply reply = {buf, 0, cap};
        curl_easy_setopt(c, CURLOPT_URL, "https://api.github.com/repos/orvia-audio/orvia/releases/latest");
        curl_easy_setopt(c, CURLOPT_USERAGENT, "Orvia");
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, cancelled);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &reply);
        if (curl_easy_perform(c) == CURLE_OK)
            curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_cleanup(c);
    }
    curl_global_cleanup();
    return (uint32_t)status;
}
#endif
