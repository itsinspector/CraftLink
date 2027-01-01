// Threads, semaphores, time and paths on calico (devkitPro's kernel for the DS).
#include <nds.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "platform/nds/nds_game.h"
#include "platform/path.h"
#include "platform/sys.h"
#include "platform/time.h"

unsigned long long sysTimeUs64() { return ndsTicks() * 1000000ull / TICK_FREQ; }
unsigned int sysTimeUs() { return (unsigned int)sysTimeUs64(); }
void sysSleepUs(unsigned int us) { threadSleep(us); }

unsigned long long ndsTicks() {
    static bool s_on = false;
    if (!s_on) { s_on = true; tickInit(); }  // Static constructors ask for the time before main().
    return tickGetCount();
}

// ---- threads

struct NdsThread { Thread t; SysThreadFn fn; unsigned int argSize; void* stack; alignas(8) unsigned char arg[512]; };
enum { MAX_THREADS = 6, MAX_SEMAS = 24 };
static NdsThread* s_threads[MAX_THREADS];

static int threadEntry(void* p) {
    NdsThread* t = (NdsThread*)p;
    return t->fn(t->argSize, t->arg);
}

SysThread sysThreadCreate(const char*, SysThreadFn fn, int, int stackBytes, int) {
    int id = 0;
    while (id < MAX_THREADS && s_threads[id]) id++;
    if (id == MAX_THREADS) return -1;
    NdsThread* t = (NdsThread*)memalign(32, sizeof(NdsThread));
    void* stack = t ? memalign(32, stackBytes) : 0;
    if (!stack) { free(t); return -1; }
    memset(t, 0, sizeof *t);
    t->fn = fn;
    t->stack = stack;
    // Below the main thread: workers use the time the frame leaves over.
    threadPrepare(&t->t, threadEntry, t, (char*)stack + stackBytes, MAIN_THREAD_PRIO + 4);
    threadAttachLocalStorage(&t->t, 0);
    s_threads[id] = t;
    return id;
}

int sysThreadStart(SysThread id, unsigned int argSize, void* argp) {
    NdsThread* t = s_threads[id];
    t->argSize = argSize < sizeof t->arg ? argSize : sizeof t->arg;
    if (argp) memcpy(t->arg, argp, t->argSize);
    threadStart(&t->t);
    return 0;
}
int sysThreadWaitEnd(SysThread id) { return threadJoin(&s_threads[id]->t); }
int sysThreadDelete(SysThread id) {
    NdsThread* t = s_threads[id];
    s_threads[id] = 0;
    free(t->stack);
    free(t);
    return 0;
}
void sysThreadExitDelete() { threadExit(0); }
int  sysThreadId() { return (int)threadGetSelf(); }
int  sysThreadPriority() { return threadGetSelf()->baseprio; }
void sysThreadSetPriority(int) {}

// ---- semaphores

struct NdsSema { volatile int count; int max; ThrListNode q; bool used; };
static NdsSema s_semas[MAX_SEMAS];

SysSema sysSemaCreate(const char*, int init, int max) {
    for (int i = 0; i < MAX_SEMAS; i++)
        if (!s_semas[i].used) {
            memset(&s_semas[i], 0, sizeof s_semas[i]);
            s_semas[i].count = init; s_semas[i].max = max; s_semas[i].used = true;
            return i;
        }
    return -1;
}
void sysSemaWait(SysSema s) {
    NdsSema* m = &s_semas[s];
    const ArmIrqState st = armIrqLockByPsr();
    while (m->count <= 0) threadBlock(&m->q, 1);
    m->count = m->count - 1;
    armIrqUnlockByPsr(st);
}
void sysSemaSignal(SysSema s) {
    NdsSema* m = &s_semas[s];
    const ArmIrqState st = armIrqLockByPsr();
    if (m->count < m->max) m->count = m->count + 1;
    if (m->q.next) threadUnblockOneByValue(&m->q, 1);
    armIrqUnlockByPsr(st);
}
void sysSemaDelete(SysSema s) { s_semas[s].used = false; }

// ---- memory, time, paths

unsigned int sysFreeMem() { return (unsigned int)((char*)getHeapLimit() - (char*)sbrk(0)) + mallinfo().fordblks; }
unsigned int sysMaxFreeMem() { return (unsigned int)((char*)getHeapLimit() - (char*)sbrk(0)); }

static char s_root[32] = "";
void ndsSetRoot(const char* root) { snprintf(s_root, sizeof s_root, "%s", root); }
const char* assetPath(const char* rel) { return rel; }
const char* savePath(const char* rel) {
    static char buf[2][300];
    static int k = 0;
    k ^= 1;
    snprintf(buf[k], sizeof buf[k], "%s%s", s_root, rel);
    return buf[k];
}
const char* pathDevice() { return s_root; }
