/* One HTTP(S) request at a time per caller, for TFFScores (runtime_tffscores.c). Windows: WinHTTP,
 * which comes with the system (the WinHTTP calls follow limen123's fork). Linux: the system's libcurl
 * (libcurl.so.4, or Debian's libcurl-gnutls.so.4), loaded when first needed, so the release needs no
 * library it does not ship and the game runs without one: requests then fail with a reason.
 * Redirects are never followed, so the token goes to the address asked for and nowhere else. */
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HTTP_AGENT "theatrhythm-fbl-pc"

static void put_error(char *error, size_t size, const char *text) {
    if (error && size) snprintf(error,size,"%s",text);
}

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

int runtime_http(const char *method, const char *url, const char *bearer, const char *content_type,
                 const void *body, size_t body_size, char *out, size_t cap, char *error, size_t error_size) {
    if (out && cap) out[0]=0;
    put_error(error,error_size,"");
    wchar_t wurl[1024], wmethod[16];
    if (!MultiByteToWideChar(CP_UTF8,0,url,-1,wurl,1024) || !MultiByteToWideChar(CP_UTF8,0,method,-1,wmethod,16)) {
        put_error(error,error_size,"address too long"); return -1;
    }
    wchar_t host[256], path[1024];
    URL_COMPONENTS parts={0};
    parts.dwStructSize=sizeof(parts);
    parts.lpszHostName=host; parts.dwHostNameLength=256;
    parts.lpszUrlPath=path; parts.dwUrlPathLength=1024;
    wchar_t extra[1024]; parts.lpszExtraInfo=extra; parts.dwExtraInfoLength=1024;
    if (!WinHttpCrackUrl(wurl,0,0,&parts)) { put_error(error,error_size,"bad address"); return -1; }
    if (wcslen(path)+wcslen(extra)>=1024) { put_error(error,error_size,"address too long"); return -1; }
    wcscat(path,extra);
    const int secure=parts.nScheme==INTERNET_SCHEME_HTTPS;
    int status=-1;
    HINTERNET session=WinHttpOpen(L"" HTTP_AGENT,WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if (!session) session=WinHttpOpen(L"" HTTP_AGENT,WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    HINTERNET connect=session ? WinHttpConnect(session,host,parts.nPort,0) : NULL;
    HINTERNET request=connect ? WinHttpOpenRequest(connect,wmethod,path,NULL,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                   secure ? WINHTTP_FLAG_SECURE : 0) : NULL;
    if (!request) {
        char text[64]; snprintf(text,sizeof(text),"WinHTTP error %lu",(unsigned long)GetLastError());
        put_error(error,error_size,text);
        goto done;
    }
    WinHttpSetTimeouts(request,10000,15000,60000,60000);
    DWORD never=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(request,WINHTTP_OPTION_REDIRECT_POLICY,&never,sizeof(never));
    wchar_t headers[1024]=L"";
    if (content_type && *content_type) {
        wchar_t type[200];
        if (!MultiByteToWideChar(CP_UTF8,0,content_type,-1,type,200)) { put_error(error,error_size,"content type too long"); goto done; }
        swprintf(headers,1024,L"Content-Type: %ls\r\n",type);
    }
    if (bearer && *bearer) {
        wchar_t token[300];
        if (!MultiByteToWideChar(CP_UTF8,0,bearer,-1,token,300)) { put_error(error,error_size,"token too long"); goto done; }
        size_t n=wcslen(headers);
        swprintf(headers+n,1024-n,L"Authorization: Bearer %ls\r\n",token);
        SecureZeroMemory(token,sizeof(token));
    }
    BOOL ok=WinHttpSendRequest(request,headers[0] ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,headers[0] ? (DWORD)-1L : 0,
                               (LPVOID)body,(DWORD)body_size,(DWORD)body_size,0);
    SecureZeroMemory(headers,sizeof(headers));
    if (ok) ok=WinHttpReceiveResponse(request,NULL);
    if (!ok) {
        const DWORD code=GetLastError();
        char text[96];
        snprintf(text,sizeof(text),code==ERROR_WINHTTP_TIMEOUT ? "timed out" :
                                   code==ERROR_WINHTTP_NAME_NOT_RESOLVED ? "cannot find the server (offline?)" :
                                   code==ERROR_WINHTTP_CANNOT_CONNECT ? "cannot connect (offline?)" :
                                   code==ERROR_WINHTTP_SECURE_FAILURE ? "secure connection failed" : "WinHTTP error %lu",
                 (unsigned long)code);
        put_error(error,error_size,text);
        goto done;
    }
    DWORD code=0, size=sizeof(code);
    WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&code,&size,WINHTTP_NO_HEADER_INDEX);
    status=(int)code;
    size_t total=0;
    DWORD got=0;
    while (out && total+1<cap && WinHttpReadData(request,out+total,(DWORD)(cap-1-total),&got) && got) total+=got;
    if (out && cap) out[total]=0;
done:
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    if (session) WinHttpCloseHandle(session);
    return status;
}

#else
#include <dlfcn.h>
#include <pthread.h>

/* The few libcurl calls used, by their stable ABI (curl.h), so building needs no curl headers. */
typedef struct curl_slist curl_slist;
enum { CURLOPT_WRITEDATA=10001, CURLOPT_URL=10002, CURLOPT_POSTFIELDS=10015, CURLOPT_USERAGENT=10018,
       CURLOPT_HTTPHEADER=10023, CURLOPT_CUSTOMREQUEST=10036, CURLOPT_WRITEFUNCTION=20011,
       CURLOPT_TIMEOUT=13, CURLOPT_CONNECTTIMEOUT=78, CURLOPT_NOSIGNAL=99, CURLOPT_FOLLOWLOCATION=52,
       CURLOPT_POSTFIELDSIZE_LARGE=30120, CURLOPT_HTTPGET=80, CURLINFO_RESPONSE_CODE=0x200002 };
static struct {
    int (*global_init)(long flags);
    void *(*init)(void);
    int (*setopt)(void *curl, int option, ...);
    int (*perform)(void *curl);
    int (*getinfo)(void *curl, int info, ...);
    void (*cleanup)(void *curl);
    curl_slist *(*slist_append)(curl_slist *list, const char *text);
    void (*slist_free_all)(curl_slist *list);
    const char *(*strerror)(int code);
} curl;
static int curl_loaded;
static pthread_once_t curl_once=PTHREAD_ONCE_INIT;

static void load_curl(void) {
    static const char *const names[]={"libcurl.so.4","libcurl-gnutls.so.4","libcurl.so"};
    void *lib=NULL;
    for (size_t i=0;i<sizeof(names)/sizeof(*names) && !lib;++i) lib=dlopen(names[i],RTLD_NOW|RTLD_LOCAL);
    if (!lib) return;
#define CURL_FN(field, name) *(void **)&curl.field=dlsym(lib,name)
    CURL_FN(global_init,"curl_global_init"); CURL_FN(init,"curl_easy_init"); CURL_FN(setopt,"curl_easy_setopt");
    CURL_FN(perform,"curl_easy_perform"); CURL_FN(getinfo,"curl_easy_getinfo"); CURL_FN(cleanup,"curl_easy_cleanup");
    CURL_FN(slist_append,"curl_slist_append"); CURL_FN(slist_free_all,"curl_slist_free_all");
    CURL_FN(strerror,"curl_easy_strerror");
#undef CURL_FN
    curl_loaded=curl.global_init && curl.init && curl.setopt && curl.perform && curl.getinfo && curl.cleanup &&
                curl.slist_append && curl.slist_free_all && curl.strerror && curl.global_init(3)==0; /* CURL_GLOBAL_ALL */
}

typedef struct { char *out; size_t cap, size; } Sink;
static size_t sink_write(char *data, size_t size, size_t count, void *user) {
    Sink *s=user;
    const size_t n=size*count;
    if (s->out && s->size+1<s->cap) {
        const size_t room=s->cap-1-s->size, take=n<room ? n : room;
        memcpy(s->out+s->size,data,take);
        s->size+=take;
        s->out[s->size]=0;
    }
    return n;
}

int runtime_http(const char *method, const char *url, const char *bearer, const char *content_type,
                 const void *body, size_t body_size, char *out, size_t cap, char *error, size_t error_size) {
    if (out && cap) out[0]=0;
    put_error(error,error_size,"");
    pthread_once(&curl_once,load_curl);
    if (!curl_loaded) { put_error(error,error_size,"libcurl not found (install curl or libcurl4)"); return -1; }
    void *c=curl.init();
    if (!c) { put_error(error,error_size,"libcurl could not start"); return -1; }
    curl_slist *headers=NULL;
    char line[320];
    if (content_type && *content_type) {
        snprintf(line,sizeof(line),"Content-Type: %s",content_type);
        headers=curl.slist_append(headers,line);
    }
    if (bearer && *bearer) {
        snprintf(line,sizeof(line),"Authorization: Bearer %s",bearer);
        headers=curl.slist_append(headers,line);
    }
    memset(line,0,sizeof(line));
    Sink sink={out,cap,0};
    curl.setopt(c,CURLOPT_URL,url);
    curl.setopt(c,CURLOPT_USERAGENT,HTTP_AGENT);
    curl.setopt(c,CURLOPT_NOSIGNAL,1L);
    curl.setopt(c,CURLOPT_FOLLOWLOCATION,0L);
    curl.setopt(c,CURLOPT_CONNECTTIMEOUT,15L);
    curl.setopt(c,CURLOPT_TIMEOUT,90L);
    curl.setopt(c,CURLOPT_WRITEFUNCTION,sink_write);
    curl.setopt(c,CURLOPT_WRITEDATA,&sink);
    if (headers) curl.setopt(c,CURLOPT_HTTPHEADER,headers);
    if (!strcmp(method,"POST")) {
        curl.setopt(c,CURLOPT_POSTFIELDS,body ? body : "");
        curl.setopt(c,CURLOPT_POSTFIELDSIZE_LARGE,(long long)body_size);
    } else if (!strcmp(method,"GET")) {
        curl.setopt(c,CURLOPT_HTTPGET,1L);
    } else {
        curl.setopt(c,CURLOPT_CUSTOMREQUEST,method);
    }
    int status=-1;
    const int r=curl.perform(c);
    if (r==0) {
        long code=0;
        curl.getinfo(c,CURLINFO_RESPONSE_CODE,&code);
        status=(int)code;
    } else {
        put_error(error,error_size,curl.strerror(r));
    }
    curl.slist_free_all(headers); /* libcurl copies the strings; the copies are freed here */
    curl.cleanup(c);
    return status;
}
#endif
