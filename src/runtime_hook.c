/* Hooks on the game's code: the stubs the runtime_*_install patches share (runtime.h, "Patching
 * game code"). */
#include "runtime.h"
#include <string.h>

unsigned char *code_jump(unsigned char *p, const void *target) {
    const uint64_t to=(uint64_t)(uintptr_t)target;
    p=code_emit(p,(const unsigned char[]){0xff,0x25,0,0,0,0},6); /* jmp [rip] */
    return code_emit(p,&to,8);
}

unsigned char *code_resume(unsigned char *p, const unsigned char *site, unsigned moved) {
    return code_jump(code_emit(p,site,moved),site+moved);
}

void code_redirect(unsigned char *site, const unsigned char *stub, unsigned moved) {
    const int32_t rel32=(int32_t)(stub-(site+5));
    site[0]=0xe9; memcpy(site+1,&rel32,4);
    memset(site+5,0x90,moved-5u);
}

/* mov [rsp+disp], reg (store) or mov reg, [rsp+disp] (load); reg in x86 numbering. */
static unsigned char *rsp_slot(unsigned char *p, int store, int reg, uint8_t disp) {
    const unsigned char bytes[]={(unsigned char)(0x48|(reg>=8 ? 4 : 0)),store ? 0x89 : 0x8b,(unsigned char)(0x44|(reg&7)<<3),0x24,disp};
    return code_emit(p,bytes,sizeof bytes);
}
/* movups [rsp+disp], xmmN (store) or movups xmmN, [rsp+disp] (load); N below 8. */
static unsigned char *xmm_slot(unsigned char *p, int store, int reg, int32_t disp) {
    const unsigned char bytes[]={0x0f,store ? 0x11 : 0x10,(unsigned char)(0x84|reg<<3),0x24};
    p=code_emit(p,bytes,sizeof bytes);
    return code_emit(p,&disp,4);
}
/* The most bytes hook_stub writes for a hook (16 moved bytes at most). */
static size_t stub_size(const HookAt *h) { return 144+16*(size_t)h->floats; }
/* The stub for `h` at `p`: the argument registers saved in a HookRegs on the stack, the xmm ones
 * after it (the call 16-byte aligned: rsp is 8 mod 16 at the entry), h->fn called, then its result
 * returned, or the registers restored and the function resumed. */
static unsigned char *hook_stub(unsigned char *p, const HookAt *h) {
    static const int args[6]={7,6,2,1,8,9}; /* rdi rsi rdx rcx r8 r9 */
    const int32_t frame=72+16*h->floats;
    p=code_emit(p,(const unsigned char[]){0x48,0x81,0xec},3); p=code_emit(p,&frame,4); /* sub rsp,frame */
    for (int i=0;i<6;++i) p=rsp_slot(p,1,args[i],(uint8_t)(8*i));
    for (int i=0;i<h->floats;++i) p=xmm_slot(p,1,i,72+16*i);
    p=code_emit(p,(const unsigned char[]){0x48,0x89,0xe7},3);                       /* mov rdi,rsp */
    const uint64_t fn=(uint64_t)(uintptr_t)h->fn;
    p=code_emit(p,(const unsigned char[]){0x48,0xb8},2); p=code_emit(p,&fn,8);     /* mov rax,fn */
    p=code_emit(p,(const unsigned char[]){0xff,0xd0,0x85,0xc0},4);                 /* call rax; test eax,eax */
    unsigned char *jnz=p; p=code_emit(p,(const unsigned char[]){0x75,0},2);        /* jnz ret */
    for (int i=0;i<6;++i) p=rsp_slot(p,0,args[i],(uint8_t)(8*i));
    for (int i=0;i<h->floats;++i) p=xmm_slot(p,0,i,72+16*i);
    p=code_emit(p,(const unsigned char[]){0x48,0x81,0xc4},3); p=code_emit(p,&frame,4); /* add rsp,frame */
    p=code_resume(p,h->function,h->moved);
    jnz[1]=(unsigned char)(p-(jnz+2));
    p=rsp_slot(p,0,0,48); p=rsp_slot(p,0,2,56);                                    /* rax, rdx = results */
    p=code_emit(p,(const unsigned char[]){0x48,0x81,0xc4},3); p=code_emit(p,&frame,4); /* add rsp,frame */
    return code_emit(p,(const unsigned char[]){0xc3},1);                           /* ret */
}

int runtime_hooks_install(const HookAt *hooks, size_t count, unsigned char **p, const unsigned char *end) {
    size_t total=0;
    for (size_t i=0;i<count;++i) total+=stub_size(&hooks[i]);
    if (end<*p || total>(size_t)(end-*p)) return -1;
    for (size_t i=0;i<count;++i) { /* every stub lands in [*p, *p+total) */
        const int64_t near=(int64_t)(*p-(hooks[i].function+5)), far=near+(int64_t)total;
        if (hooks[i].moved<5 || hooks[i].moved>16 || near!=(int32_t)near || far!=(int32_t)far) return -1;
    }
    for (size_t i=0;i<count;++i) {
        unsigned char *stub=*p;
        *p=hook_stub(*p,&hooks[i]);
        code_redirect(hooks[i].function,stub,hooks[i].moved);
    }
    return 0;
}

int runtime_hooks_install_sites(unsigned char *module, const GameCode *at, const GameHook *hooks, size_t count,
                                unsigned char **p, const unsigned char *end) {
    HookAt list[64];
    if (count>sizeof(list)/sizeof(*list)) return -1;
    for (size_t i=0;i<count;++i)
        list[i]=(HookAt){module+at[hooks[i].site].offset,at[hooks[i].site].moved,hooks[i].fn,hooks[i].floats};
    return runtime_hooks_install(list,count,p,end);
}

unsigned char *code_call_stub(unsigned char *p, void (ABI *fn)(unsigned char *), unsigned char *site, unsigned moved) {
    const uint64_t call=(uint64_t)(uintptr_t)fn;
    p=code_emit(p,(const unsigned char[]){0x57,0x56,0x52,0x51,0x41,0x50,0x41,0x51},8); /* push rdi rsi rdx rcx r8 r9 */
    p=code_emit(p,(const unsigned char[]){0x48,0x83,0xec,0x08},4);                     /* sub rsp,8 (16-aligned) */
    p=code_emit(p,(const unsigned char[]){0x48,0xb8},2); p=code_emit(p,&call,8);       /* mov rax,fn */
    p=code_emit(p,(const unsigned char[]){0xff,0xd0},2);                               /* call rax (rdi: this) */
    p=code_emit(p,(const unsigned char[]){0x48,0x83,0xc4,0x08},4);                     /* add rsp,8 */
    p=code_emit(p,(const unsigned char[]){0x41,0x59,0x41,0x58,0x59,0x5a,0x5e,0x5f},8); /* pop r9 r8 rcx rdx rsi rdi */
    return code_resume(p,site,moved);
}
