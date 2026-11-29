#include <errno.h>
#include <unistd.h>

#include "files.h"
#include "ucrt.h"

static uint32_t failed(const Cpu *c, int error)
{
    st32(c->fs + TEB_ERRNO, ucrt_errno(error));
    return (uint32_t)-1;
}

// 0 exists, 2 writable, 4 readable, 6 both
CDECL(ucrt, _access, uint32_t path, uint32_t mode)
{
    char host[1024];

    if (mode & ~6u)
        return failed(c, EINVAL);

    if (!win32_host_path(text(path), host, sizeof host))
        return failed(c, ENOENT);

    int wanted = (mode & 2 ? W_OK : 0) | (mode & 4 ? R_OK : 0);
    return access(host, wanted ? wanted : F_OK) ? failed(c, errno) : 0;
}

CDECL(ucrt, remove, uint32_t path)
{
    char host[1024];

    if (!win32_host_path(text(path), host, sizeof host))
        return failed(c, ENOENT);

    return unlink(host) ? failed(c, errno) : 0;
}
