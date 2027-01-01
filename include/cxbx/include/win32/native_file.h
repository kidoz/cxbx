// SPDX-License-Identifier: MIT
#pragma once

namespace cxbx::platform
{
// Borrow the mounted directory and converted path for one guest request.
struct NativeFilePath
{
    void* root;
    wchar_t* name;
    unsigned long flags;

    long Open(void** out, unsigned long access, void* status, void* allocation, unsigned long attributes,
              unsigned long share, unsigned long disposition, unsigned long options) const;
    long Delete() const;
    long Attributes(void* out) const;
    bool RemoveEmptyDirectory() const;
};

// A read-only mapping keeps the backing file alive after the caller
// closes its handle and never moves the caller's file pointer.
class ReadOnlyFileView
{
public:
    ReadOnlyFileView() = default;
    ~ReadOnlyFileView();
    ReadOnlyFileView(const ReadOnlyFileView&) = delete;
    ReadOnlyFileView& operator=(const ReadOnlyFileView&) = delete;

    bool Open(void* file, unsigned long offset);
    const unsigned char* Data() const { return data; }
    unsigned long Size() const { return size; }

private:
    void* view = nullptr;
    const unsigned char* data = nullptr;
    unsigned long size = 0;
};

struct NativeFile
{
    void* handle;
    static constexpr unsigned long DirectoryHeader = 64;

    long ReadDirectory(void* storage, unsigned long capacity, wchar_t* mask, bool restart) const;
    long Transfer(bool read, void* event, void* apc, void* context, void* status,
                  void* buffer, unsigned long length, void* offset) const;
    long TransferAndWait(bool read, void* buffer, unsigned long length, void* offset, unsigned long& information) const;
    long Query(void* status, void* buffer, unsigned long length, unsigned long type, bool volume) const;
    long SetInfo(void* status, void* buffer, unsigned long length, unsigned long type) const;
    bool Flush() const;
    unsigned long Wait(unsigned long milliseconds) const;
};
} // namespace cxbx::platform
