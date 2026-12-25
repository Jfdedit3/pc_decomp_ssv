#include <assert.h>
#include <stdint.h>
#include <stdio.h>
enum { VOID_OBJ_EVENT, VOID_OBJ_THREAD, VOID_OBJ_PROCESS, VOID_OBJ_TIMER, VOID_OBJ_SEMAPHORE, VOID_OBJ_MUTEX };
typedef struct { int kind, signaled, manual_reset, count; uint32_t owner; int recursion; } void_object;
#define WAIT_OBJECT_0_ 0u
#include "../android/host/wait_ready.h"
static uint32_t poll(int count, void_object **o, int all, uint32_t tid) {
    uint32_t result = 258;
    wait_try_ready(count, o, all, tid, &result);
    return result;
}
int main(void) {
    void_object a = { .kind=VOID_OBJ_EVENT, .signaled=1 }, m = { .kind=VOID_OBJ_EVENT, .signaled=1, .manual_reset=1 };
    void_object s = { .kind=VOID_OBJ_SEMAPHORE, .count=2 }, x = { .kind=VOID_OBJ_MUTEX };
    void_object *v[] = { &a, &m, &s, &x };
    assert(poll(1,v,0,1)==0 && !a.signaled);
    assert(poll(1,v,0,1)==258);
    assert(poll(1,v+1,0,1)==0 && m.signaled);
    assert(poll(1,v+1,0,1)==0 && m.signaled);
    assert(poll(1,v+2,0,1)==0 && s.count==1);
    assert(poll(1,v+3,0,1)==0 && x.owner==1 && x.recursion==1);
    assert(poll(1,v+3,0,1)==0 && x.recursion==2);
    assert(poll(1,v+3,0,2)==258 && x.owner==1 && x.recursion==2);
    assert(poll(4,v,0,2)==1 && m.signaled);
    assert(poll(4,v,1,1)==258 && s.count==1 && x.recursion==2);
    a.signaled=1;
    assert(poll(4,v,1,1)==0 && !a.signaled && m.signaled && s.count==0 && x.recursion==3);
    puts("wait readiness semantics: PASS");
    return 0;
}
