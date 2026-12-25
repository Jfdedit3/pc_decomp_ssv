/* Shared wait readiness and consumption; caller holds wait_lock. */
static int object_ready(void_object *o, uint32_t tid)
{
    switch (o->kind) {
    case VOID_OBJ_EVENT: case VOID_OBJ_THREAD: case VOID_OBJ_PROCESS: case VOID_OBJ_TIMER:
        return o->signaled;
    case VOID_OBJ_SEMAPHORE:
        return o->count > 0;
    case VOID_OBJ_MUTEX:
        return o->owner == 0 || o->owner == tid;
    default:
        return 1;                     /* files and others: always signaled */
    }
}

static void object_consume(void_object *o, uint32_t tid)
{
    switch (o->kind) {
    case VOID_OBJ_EVENT: case VOID_OBJ_TIMER:
        if (!o->manual_reset) o->signaled = 0;
        break;
    case VOID_OBJ_SEMAPHORE:
        --o->count;
        break;
    case VOID_OBJ_MUTEX:
        o->owner = tid;
        ++o->recursion;
        break;
    default:
        break;
    }
}


static int wait_try_ready(int count, void_object **objects, int wait_all, uint32_t tid, uint32_t *result)
{
    if (wait_all) {
        for (int i = 0; i < count; ++i) if (!object_ready(objects[i], tid)) return 0;
        for (int i = 0; i < count; ++i) object_consume(objects[i], tid);
        *result = WAIT_OBJECT_0_;
        return 1;
    }
    for (int i = 0; i < count; ++i) if (object_ready(objects[i], tid)) {
        object_consume(objects[i], tid);
        *result = WAIT_OBJECT_0_ + (uint32_t)i;
        return 1;
    }
    return 0;
}
