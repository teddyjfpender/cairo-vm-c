#ifndef SNOS_PUBLISH_INTERNAL_H
#define SNOS_PUBLISH_INTERNAL_H
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

/* tmp is a private writable sibling path. The data must already have
 * been synced and the descriptor closed. Never replace an existing path.
 * After link succeeds a later failure may leave a valid destination.
 * No success acknowledgement until both namespace changes are synced. */
static inline int snos_publish_synced(char *tmp, const char *dest) {
    char *slash = strrchr(tmp,'/');
    if (slash) *slash = 0;
    int dir = open(!slash ? "." : slash == tmp ? "/" : tmp,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if (slash) *slash = '/';
    int linked = dir >= 0 && !link(tmp,dest);
    int removed = !unlink(tmp);
    if (dir < 0) return 0;
    int synced = !fsync(dir);
    return !close(dir) && linked && removed && synced;
}
#endif
