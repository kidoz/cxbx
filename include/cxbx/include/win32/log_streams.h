#ifndef CXBX_LOG_STREAMS_H
#define CXBX_LOG_STREAMS_H

namespace cxbx::platform
{
// Share append access across launcher and child. A null path selects NUL.
void RedirectLogStreams(const char* path, bool unbuffered);
} // namespace cxbx::platform

#endif // CXBX_LOG_STREAMS_H
