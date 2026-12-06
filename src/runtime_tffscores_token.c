/* The TFFScores token file, the server's address and replies for the log (runtime.h). */
#include "runtime.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* <folder>/tffscores_token.txt, which the setup writes (setup/setup.cpp, write_token) and players
 * may edit: the token on its first line (blank lines, spaces and tabs around it and a UTF-8 BOM
 * before it are ignored); the setup keeps who logged in on the next line, which the game does not
 * read. Returns 1 with the token in `out`, 0 when there is none (no file, or an empty one:
 * the player stays offline), -1 when the line holds something that cannot be a token (more than one
 * word, a byte outside printable ASCII, or longer than TFFSCORES_TOKEN_MAX). */
int runtime_tffscores_read_token(const char *folder, char *out, size_t size) {
    if (out && size) out[0]=0;
    char path[4400];
    FILE *f=folder && snprintf(path,sizeof(path),"%s/tffscores_token.txt",folder)<(int)sizeof(path) ? fopen(path,"rb") : NULL;
    if (!f) return 0;
    char text[TFFSCORES_TOKEN_MAX+512];
    const size_t n=fread(text,1,sizeof(text)-1,f);
    const int more=fgetc(f)!=EOF;
    fclose(f);
    text[n]=0;
    size_t start=n>=3 && !memcmp(text,"\xef\xbb\xbf",3) ? 3 : 0;
    while (start<n && strchr(" \t\r\n",text[start])) ++start;
    size_t end=start;
    while (end<n && text[end]!='\r' && text[end]!='\n') ++end;
    const int whole=end<n || !more; /* the first line ends in what was read */
    while (end>start && strchr(" \t",text[end-1])) --end;
    int r=start==end && whole ? 0 : 1;
    if (!whole || end-start>TFFSCORES_TOKEN_MAX || end-start>=size) r=-1;
    for (size_t i=start;i<end && r==1;++i) if (text[i]<0x21 || text[i]>0x7e) r=-1;
    if (r==1) { memcpy(out,text+start,end-start); out[end-start]=0; }
    memset(text,0,sizeof(text));
    return r;
}

int runtime_tffscores_server(char *out, size_t size) {
    snprintf(out,size,"https://tffscores.com");
    const char *url=getenv("THEATRHYTHM_TFFSCORES_URL");
    if (!url || !*url) return 0;
    const int ok=!strncmp(url,"http://127.0.0.1",16) || !strncmp(url,"http://localhost",16) || !strncmp(url,"https://",8);
    if (!ok || strlen(url)>=size) return -1;
    snprintf(out,size,"%s",url);
    return 0;
}

/* A server reply for the log: at most `size`-1 bytes, control bytes as spaces, and `secret` (the
 * token), should the reply ever hold it, replaced by <token>. */
void runtime_tffscores_redact(const char *reply, const char *secret, char *out, size_t size) {
    const size_t t=secret ? strlen(secret) : 0;
    size_t n=0;
    for (const char *p=reply ? reply : "";*p && n+1<size;) {
        if (t && !strncmp(p,secret,t)) {
            for (const char *s="<token>";*s && n+1<size;) out[n++]=*s++;
            p+=t;
        } else {
            out[n++]=(unsigned char)*p<0x20 ? ' ' : *p;
            ++p;
        }
    }
    out[n]=0;
}
