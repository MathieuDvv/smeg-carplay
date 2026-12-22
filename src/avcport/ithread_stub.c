/* Single-thread stand-in for libavc's ithread.c: the module never creates decoder threads (num_cores = 1). */
#include "ih264_typedefs.h"
#include "ithread.h"
UWORD32 ithread_get_handle_size(void) { return 8; }
UWORD32 ithread_get_mutex_lock_size(void) { return 8; }
WORD32 ithread_create(void *h, void *a, void *s, void *g) { return -1; }
void ithread_exit(void *v) { }
WORD32 ithread_join(void *t, void **v) { return 0; }
WORD32 ithread_get_mutex_struct_size(void) { return 8; }
WORD32 ithread_mutex_init(void *m) { return 0; }
WORD32 ithread_mutex_destroy(void *m) { return 0; }
WORD32 ithread_mutex_lock(void *m) { return 0; }
WORD32 ithread_mutex_unlock(void *m) { return 0; }
void ithread_yield(void) { }
void ithread_sleep(UWORD32 t) { }
void ithread_msleep(UWORD32 t) { }
void ithread_usleep(UWORD32 t) { }
UWORD32 ithread_get_sem_struct_size(void) { return 8; }
WORD32 ithread_sem_init(void *s, WORD32 p, UWORD32 v) { return 0; }
WORD32 ithread_sem_post(void *s) { return 0; }
WORD32 ithread_sem_wait(void *s) { return 0; }
WORD32 ithread_sem_destroy(void *s) { return 0; }
WORD32 ithread_set_affinity(WORD32 c) { return 0; }
void ithread_set_name(CHAR *n) { }
WORD32 ithread_get_cond_struct_size(void) { return 8; }
WORD32 ithread_cond_init(void *c) { return 0; }
WORD32 ithread_cond_destroy(void *c) { return 0; }
WORD32 ithread_cond_wait(void *c, void *m) { return 0; }
WORD32 ithread_cond_signal(void *c) { return 0; }
UWORD32 ithread_get_cond_size(void) { return 8; }
WORD32 ithread_cond_broadcast(void *c) { return 0; }
