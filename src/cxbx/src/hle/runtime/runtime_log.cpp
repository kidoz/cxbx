#include "runtime_log.h"
#include "core/environment.h"
#include "win32/log_streams.h"

bool EmuGetLogFile(char* path, unsigned long capacity)
{
    const auto length = cxbx::platform::ReadEnvironment("CXBX_LOG_FILE", path, capacity);
    return length != 0 && length < capacity;
}

void EmuConfigureLogFile(const char* fallback)
{
    char path[260];
    const char* log = EmuGetLogFile(path, sizeof(path)) ? path : fallback;
    cxbx::platform::RedirectLogStreams(log && *log ? log : nullptr, cxbx::platform::HasEnvironment("CXBX_LOG_UNBUFFERED"));
}
