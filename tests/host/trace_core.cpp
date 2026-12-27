#include "core/trace.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <process.h>
#include <string>
#include <thread>
#include <vector>

namespace
{

struct StaticFlightProbe
{
    StaticFlightProbe() noexcept
    {
        cxbx::trace::RecordFlight(cxbx::trace::Event::KernelBoundary, 0xCAFEU);
    }
};

StaticFlightProbe g_StaticFlightProbe{};

[[noreturn]] void Fail(const char* message)
{
    std::fprintf(stderr, "trace_core_test: %s\n", message);
    std::exit(1);
}

std::string ReadAll(std::FILE* file)
{
    if(std::fflush(file) != 0 || std::fseek(file, 0, SEEK_END) != 0)
    {
        Fail("could not seek trace output");
    }
    const long length = std::ftell(file);
    if(length < 0 || std::fseek(file, 0, SEEK_SET) != 0)
    {
        Fail("could not measure trace output");
    }
    std::string text(static_cast<std::size_t>(length), '\0');
    if(!text.empty() && std::fread(text.data(), 1, text.size(), file) != text.size())
    {
        Fail("could not read trace output");
    }
    return text;
}

struct FlightSummary
{
    bool staticRecord = false;
    bool childRecord = false;
    bool fallbackRecord = false;
};

void CollectFlight(const cxbx::trace::TraceRecord& record, void* context) noexcept
{
    auto& summary = *static_cast<FlightSummary*>(context);
    summary.staticRecord |= record.argument == 0xCAFEU;
    summary.childRecord |= record.argument == 0xBEEFU;
    summary.fallbackRecord |= record.argument == 0xF00DU;
}

struct EventFileHeader
{
    char magic[8];
    std::uint16_t fileVersion;
    std::uint16_t grammarVersion;
    std::uint16_t recordSchemaVersion;
    std::uint16_t headerSize;
    std::uint64_t tickFrequency;
    std::uint32_t recordSize;
    std::uint32_t reserved;
};

static_assert(sizeof(EventFileHeader) == 32);

void CheckEventFile(const char* path)
{
    std::FILE* file = nullptr;
    if(fopen_s(&file, path, "rb") != 0 || file == nullptr)
    {
        Fail("could not open binary trace output");
    }
    EventFileHeader header{};
    if(std::fread(&header, sizeof(header), 1, file) != 1 ||
       std::memcmp(header.magic, "CXBXEVT", 7) != 0 || header.fileVersion != 1 ||
       header.grammarVersion != cxbx::trace::kTraceGrammarVersion ||
       header.recordSchemaVersion != cxbx::trace::kTraceRecordSchemaVersion ||
       header.headerSize != sizeof(header) || header.recordSize != sizeof(cxbx::trace::TraceRecord) ||
       header.tickFrequency == 0)
    {
        std::fclose(file);
        Fail("binary trace header mismatch");
    }

    std::vector<cxbx::trace::TraceRecord> records;
    cxbx::trace::TraceRecord record{};
    while(std::fread(&record, sizeof(record), 1, file) == 1)
    {
        records.push_back(record);
    }
    std::fclose(file);

    using cxbx::trace::Event;
    if(records.size() < 2 || records.front().event != static_cast<std::uint16_t>(Event::SyncStart) ||
       records.back().event != static_cast<std::uint16_t>(Event::SyncComplete) ||
       records.front().threadIndex != 0 || records.back().threadIndex != 0)
    {
        Fail("sync coverage markers missing");
    }
    std::size_t operands = 0;
    bool d3d = false;
    bool mmio = false;
    bool attached = false;
    bool d3dCall = false;
    bool d3dWait = false;
    bool d3dReturn = false;
    bool nv2aMethod = false;
    bool singleStep = false;
    bool mediaUpdate = false;
    bool mediaPresent = false;
    bool audioQueued = false;
    bool audioCompleted = false;
    bool audioStarved = false;
    bool waitSatisfied = false;
    bool waitTimeout = false;
    for(std::size_t index = 0; index < records.size(); ++index)
    {
        const cxbx::trace::TraceRecord& item = records[index];
        if(item.event == static_cast<std::uint16_t>(Event::NtOperand))
        {
            if(index + 3 >= records.size() || records[index + 3].localSequence != item.localSequence ||
               records[index + 3].argument != 77 || item.argument != operands)
            {
                Fail("corrupt NT operand group");
            }
            ++operands;
        }
        d3d |= item.event == static_cast<std::uint16_t>(cxbx::trace::Event::D3dBoundary) &&
               item.argument == 0x1234U;
        mmio |= item.event == static_cast<std::uint16_t>(cxbx::trace::Event::MmioAccess) &&
                item.argument == 0x5678U;
        attached |= item.event ==
                    static_cast<std::uint16_t>(cxbx::trace::Event::ThreadAttach);
        if(item.event == static_cast<std::uint16_t>(cxbx::trace::Event::D3dCall) &&
           index + 3 < records.size())
        {
            d3dCall = item.argument == static_cast<std::uint32_t>(cxbx::trace::D3dApi::Clear) &&
                      records[index + 1].argument == item.localSequence &&
                      records[index + 2].argument == 1 &&
                      records[index + 3].argument == 0xD3D0BEEFU;
        }
        if(item.event == static_cast<std::uint16_t>(cxbx::trace::Event::D3dWait) &&
           index + 3 < records.size())
        {
            d3dWait =
                item.argument ==
                    static_cast<std::uint32_t>(cxbx::trace::D3dWaitReason::SingleStep) &&
                records[index + 2].argument == 7 && records[index + 3].argument == 1;
        }
        if(item.event == static_cast<std::uint16_t>(cxbx::trace::Event::D3dReturn) &&
           index + 2 < records.size())
        {
            d3dReturn =
                item.argument == static_cast<std::uint32_t>(cxbx::trace::D3dApi::Clear) &&
                records[index + 2].argument == 0x8876086CU;
        }
        if(item.event == static_cast<std::uint16_t>(cxbx::trace::Event::Nv2aMethod) &&
           index + 2 < records.size())
        {
            nv2aMethod = item.argument == 0x97 && records[index + 1].argument == 0x300 &&
                         records[index + 2].argument == 0xA5A5A5A5U;
        }
        if(item.event ==
               static_cast<std::uint16_t>(cxbx::trace::Event::SingleStepInstruction) &&
           index + 1 < records.size())
        {
            singleStep = item.argument == 0x1000 && records[index + 1].argument == 0x2000;
        }
        mediaUpdate |=
            item.event ==
                static_cast<std::uint16_t>(cxbx::trace::Event::MediaOverlayUpdate) &&
            item.argument == 41;
        mediaPresent |=
            item.event == static_cast<std::uint16_t>(cxbx::trace::Event::MediaPresent) &&
            item.argument == 41;
        audioQueued |=
            item.event ==
                static_cast<std::uint16_t>(cxbx::trace::Event::AudioPacketQueued) &&
            item.argument == 4096;
        audioCompleted |=
            item.event ==
                static_cast<std::uint16_t>(cxbx::trace::Event::AudioPacketCompleted) &&
            item.argument == 4096;
        audioStarved |=
            item.event == static_cast<std::uint16_t>(cxbx::trace::Event::AudioStarved) &&
            item.argument == 8192;
        waitSatisfied |=
            item.event ==
                static_cast<std::uint16_t>(cxbx::trace::Event::SyncWaitSatisfied) &&
            item.argument == 2;
        waitTimeout |=
            item.event ==
                static_cast<std::uint16_t>(cxbx::trace::Event::SyncWaitTimeout) &&
            item.argument == 16;
    }
    if(operands != 1024)
    {
        Fail("sync burst was not fully drained");
    }
    if(!d3d || !mmio || !attached || !d3dCall || !d3dWait || !d3dReturn ||
       !nv2aMethod || !singleStep || !mediaUpdate || !mediaPresent || !audioQueued ||
       !audioCompleted || !audioStarved || !waitSatisfied || !waitTimeout)
    {
        Fail("binary trace records are incomplete");
    }
}

void CheckTriggerAndPolls(const char* path)
{
    using namespace cxbx::trace;
    std::FILE* output = nullptr;
    if(tmpfile_s(&output) != 0 || _putenv_s("CXBX_TRACE_EVT_FILE", path) != 0 ||
       _putenv_s("CXBX_COMPACT_MMIO", "1") != 0 ||
       _putenv_s("CXBX_TRACE_TRIGGER", "failed_hresult") != 0)
    {
        Fail("could not configure trigger test");
    }
    Initialize(output);
    SetEnabled(Channel::D3d, true);
    SetEnabled(Channel::Mmio, true);
    // Each producer fits in a single ring. Joined producers get successive
    // slot numbers so no wall-clock sleeps are needed to fill the window.
    for(unsigned int batch = 0; batch < 2; ++batch)
    {
        std::thread producer([batch]
                             {
            for(unsigned int n=0;n<600;++n)
            {
                RecordBinary(Event::MmioAccess,600*batch+n);
            } });
        producer.join();
    }
    std::thread failure([]
                        {
        RecordD3dReturn(D3dApi::Clear,1,0);
        RecordD3dReturn(D3dApi::Clear,2,0x80004005U);
        for(unsigned int n=0;n<300;++n)
        {
            RecordBinary(Event::MmioAccess,2000+n);
        } });
    failure.join();
    for(unsigned int i = 0; i < 10000; ++i)
    {
        if(!CompactMmioCompare(0x10, 0x20, i == 9999 ? 1U : 0U, 0))
        {
            Fail("unexpected compact poll fallback");
        }
    }
    Shutdown();
    const auto text = ReadAll(output);
    std::fclose(output);
    unsigned long total = 0;
    for(auto at = text.find(" count="); at != std::string::npos; at = text.find(" count=", at + 1))
    {
        total += std::strtoul(text.c_str() + at + 7, nullptr, 10);
    }
    if(total != 10000 || text.find("left=0x00000001") == std::string::npos)
    {
        Fail("poll count or transition lost");
    }
    std::FILE* file = nullptr;
    if(fopen_s(&file, path, "rb") != 0 || std::fseek(file, sizeof(EventFileHeader), SEEK_SET) != 0)
    {
        Fail("missing trigger output");
    }
    TraceRecord item{};
    unsigned int before = 0, after = 0, returns = 0, parts = 0;
    bool armed = false, hit = false, ended = false;
    while(std::fread(&item, sizeof(item), 1, file) == 1)
    {
        switch(static_cast<Event>(item.event))
        {
            case Event::CaptureArmed:
                armed = item.argument == static_cast<unsigned int>(CaptureReason::FailedHresult);
                break;
            case Event::CaptureHit:
                hit = true;
                break;
            case Event::CaptureEnd:
                ended = item.argument == 256;
                break;
            case Event::MmioAccess:
                if(item.argument != (hit ? 2000 + after++ : 177 + before++))
                {
                    Fail("incorrect retained MMIO range");
                }
                break;
            case Event::D3dReturn:
                if(hit != (returns == 1))
                {
                    Fail("wrong HRESULT triggered capture");
                }
                ++returns;
                break;
            case Event::Continuation0:
            case Event::Continuation1:
                ++parts;
                break;
            case Event::ThreadAttach:
                break;
            default:
                Fail("unexpected event or loss in bounded capture");
        }
    }
    std::fclose(file);
    if(!armed || !hit || !ended || before != 1023 || after != 256 || returns != 2 || parts != 6)
    {
        Fail("incomplete trigger window");
    }
}

} // namespace

int Run()
{
    char eventPath[64]{};
    std::snprintf(eventPath, sizeof(eventPath), "trace_core_test_%d.evt", _getpid());
    std::remove(eventPath);
    if(_putenv_s("CXBX_TRACE", "sync") != 0 || _putenv_s("CXBX_TRACE_EVT_FILE", eventPath) != 0 ||
       _putenv_s("CXBX_TRACE_TRIGGER", "") != 0 || _putenv_s("CXBX_COMPACT_MMIO", "") != 0)
    {
        Fail("could not configure binary trace output");
    }

    cxbx::trace::TraceRecord initialFlight[2]{};
    if(cxbx::trace::CopyCurrentFlight(initialFlight, 2) != 1 ||
       initialFlight[0].event !=
           static_cast<std::uint16_t>(cxbx::trace::Event::KernelBoundary) ||
       initialFlight[0].argument != 0xCAFEU || initialFlight[0].localSequence != 1)
    {
        Fail("flight recorder is not safe during static initialization");
    }

    std::FILE* output = nullptr;
    if(tmpfile_s(&output) != 0 || output == nullptr)
    {
        Fail("tmpfile failed");
    }

    cxbx::trace::Initialize(output);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::D3d, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::Mmio, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::Nv2a, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::SingleStep, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::Media, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::Audio, true);
    cxbx::trace::SetEnabled(cxbx::trace::Channel::Sync, true);
    cxbx::trace::RecordBinary(cxbx::trace::Event::D3dBoundary, 0x1234U);
    const std::uint32_t d3dSequence =
        cxbx::trace::RecordD3dCall(cxbx::trace::D3dApi::Clear, 1, 0xD3D0BEEFU);
    cxbx::trace::RecordD3dWait(cxbx::trace::D3dWaitReason::SingleStep, d3dSequence, 7,
                               true);
    cxbx::trace::RecordD3dReturn(cxbx::trace::D3dApi::Clear, d3dSequence, 0x8876086CU);
    cxbx::trace::RecordNv2aMethod(0x97, 0x300, 0xA5A5A5A5U);
    cxbx::trace::RecordSingleStep(0x1000, 0x2000);

    std::thread child([]()
                      {
        cxbx::trace::RecordFlight(cxbx::trace::Event::D3dBoundary, 0xBEEFU);
        cxbx::trace::RecordBinary(cxbx::trace::Event::MmioAccess, 0x5678U); });
    child.join();
    cxbx::trace::RecordFlightFallback(cxbx::trace::Event::MmioAccess, 0xF00DU);
    FlightSummary flightSummary{};
    cxbx::trace::VisitAllFlight(CollectFlight, &flightSummary);
    if(!flightSummary.staticRecord || !flightSummary.childRecord ||
       !flightSummary.fallbackRecord)
    {
        Fail("all-thread flight visitation missed a persistent record");
    }

    int evaluated = 0;
    CXBX_TRACE_TEXT(cxbx::trace::Channel::Kernel, "call", "value=%d", ++evaluated);
    if(evaluated != 0)
    {
        Fail("disabled channel evaluated macro arguments");
    }

    CXBX_TRACE_TEXT(cxbx::trace::Channel::D3d, "call", "api=Clear flags=0x%08X", 1U);
    cxbx::trace::Warn(cxbx::trace::Channel::D3d, "ret", "api=Clear hr=0x%08X", 0U);
    const std::string longPayload(400, 'x');
    CXBX_TRACE_TEXT(cxbx::trace::Channel::D3d, "call", "payload=%s", longPayload.c_str());
    cxbx::trace::RecordBinary(cxbx::trace::Event::MediaOverlayUpdate, 41);
    cxbx::trace::RecordBinary(cxbx::trace::Event::MediaPresent, 41);
    cxbx::trace::RecordBinary(cxbx::trace::Event::AudioPacketQueued, 4096);
    cxbx::trace::RecordBinary(cxbx::trace::Event::AudioPacketCompleted, 4096);
    cxbx::trace::RecordBinary(cxbx::trace::Event::AudioStarved, 8192);
    cxbx::trace::RecordBinary(cxbx::trace::Event::SyncWaitSatisfied, 2);
    cxbx::trace::RecordBinary(cxbx::trace::Event::SyncWaitTimeout, 16);
    cxbx::trace::Flush();
    cxbx::trace::DumpFlightEmergency();
    for(std::uint32_t i = 0; i < 1024; ++i)
    {
        cxbx::trace::RecordDetail(cxbx::trace::Event::NtOperand, i, 0, 0x40000000u, 77);
    }
    cxbx::trace::Shutdown();
    if(_putenv_s("CXBX_TRACE_EVT_FILE", "") != 0)
    {
        Fail("could not clear binary trace output configuration");
    }

    const std::string text = ReadAll(output);
    std::fclose(output);

    if(text.find("TRACE| v=2 start qpc_hz=") != 0)
    {
        Fail("missing eager version banner");
    }
    if(text.find("D3D| call tick=") == std::string::npos ||
       text.find(" lseq=8 api=Clear flags=0x00000001") == std::string::npos)
    {
        Fail("canonical call envelope mismatch");
    }
    if(text.find("D3D| ret tick=") == std::string::npos ||
       text.find(" lseq=9 api=Clear hr=0x00000000") == std::string::npos)
    {
        Fail("canonical return envelope mismatch");
    }
    if(text.find(" lseq=10 payload=") == std::string::npos ||
       text.find("...!\n") == std::string::npos)
    {
        Fail("truncated payload marker mismatch");
    }
    if(text.find("FLIGHT| tick=") == std::string::npos ||
       text.find(" arg=0x0000CAFE\n") == std::string::npos ||
       text.find(" arg=0x0000BEEF\n") == std::string::npos ||
       text.find(" arg=0x0000F00D\n") == std::string::npos ||
       text.find("FLIGHT| fallback_dropped=0\n") == std::string::npos)
    {
        Fail("emergency flight output is incomplete");
    }

    CheckEventFile(eventPath);
    CheckTriggerAndPolls(eventPath);
    std::remove(eventPath);

    return 0;
}

int main() noexcept
{
    try
    {
        return Run();
    }
    catch(...)
    {
        std::fprintf(stderr, "trace_core_test: unexpected exception\n");
        return 1;
    }
}
