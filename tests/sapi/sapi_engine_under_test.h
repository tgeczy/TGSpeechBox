// The SAPI engine under test and a host for it, shared by the test files.
//
// The DLL is loaded from a staging folder laid out like an install, through
// DllGetClassObject, so no registration is needed and the build under test is
// the one in this tree.  The voice token is a throwaway key under HKCU.

#pragma once

#include "doctest.h"

#include <windows.h>
#include <sapi.h>
#include <sapiddk.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef TGSB_SAPI_STAGE_DLL
#error "TGSB_SAPI_STAGE_DLL must name the staged TGSpeechSapi.dll"
#endif

// The settings app's own load and save code (settings_app_under_test.cpp).
namespace settings_app_test {
int inflectionSliderOnOpen(const std::wstring& iniPath);
bool pressOk(const std::wstring& iniPath, int inflectionSlider);
}

namespace {

// {70E56986-4B3C-4CE1-B1F1-C861EE906FFD}, ISpTTSEngineImpl in src/sapi.
const CLSID kEngineClsid = {0x70e56986, 0x4b3c, 0x4ce1, {0xb1, 0xf1, 0xc8, 0x61, 0xee, 0x90, 0x6f, 0xfd}};

const wchar_t kTokenKey[] = L"Software\\TGSpeechBoxTests\\SapiEngineVoice";

// The engine reads %APPDATA%\TGSpeechSapi\settings.ini and logs to the temp
// folder.  Both are pointed into the staging folder before the DLL is loaded,
// so the tests neither read the settings of whoever runs them nor leave
// anything behind, and a test can write the settings.ini it needs.
std::wstring stageDir() {
    std::wstring dll = TGSB_SAPI_STAGE_DLL;   // <stage>/x64/TGSpeechSapi.dll
    for (wchar_t& c : dll) if (c == L'/') c = L'\\';
    dll.resize(dll.find_last_of(L'\\'));      // <stage>/x64
    dll.resize(dll.find_last_of(L'\\'));      // <stage>
    return dll;
}
std::wstring settingsPath() { return stageDir() + L"\\appdata\\TGSpeechSapi\\settings.ini"; }
std::wstring tempDir() { return stageDir() + L"\\temp"; }

// Replace the settings.ini with these "[Section]\nkey=value" lines; an empty
// text removes the file (a fresh install has none).
void writeSettings(const std::string& ini) {
    const std::wstring path = settingsPath();
    DeleteFileW(path.c_str());
    if (ini.empty()) return;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    DWORD written = 0;
    WriteFile(h, ini.data(), static_cast<DWORD>(ini.size()), &written, nullptr);
    CloseHandle(h);
}

const struct PrivateProfile {
    PrivateProfile() {
        const std::wstring appdata = stageDir() + L"\\appdata";
        CreateDirectoryW(appdata.c_str(), nullptr);
        CreateDirectoryW((appdata + L"\\TGSpeechSapi").c_str(), nullptr);
        CreateDirectoryW(tempDir().c_str(), nullptr);
        SetEnvironmentVariableW(L"APPDATA", appdata.c_str());
        SetEnvironmentVariableW(L"TMP", tempDir().c_str());
        SetEnvironmentVariableW(L"TEMP", tempDir().c_str());
        DeleteFileW(settingsPath().c_str());
    }
} kPrivateProfile;

// A SAPI host, as the engine sees it.
class HostSite : public ISpTTSEngineSite {
public:
    std::vector<int16_t> audio;
    // Answer SPVES_ABORT once this much audio has been written (bytes).
    size_t abortAfterBytes = SIZE_MAX;
    long rate = 0;
    USHORT volume = 100;
    size_t bytes = 0;
    // The bookmarks the engine reported: the mark and its byte offset.
    struct Mark { std::wstring name; ULONGLONG offset; };
    std::vector<Mark> marks;
    // Ask to skip skipCount sentences (ISpVoice::Skip) once this much audio
    // has been written (bytes).  As in SAPI, SPVES_SKIP stays set until the
    // engine answers with CompleteSkip.
    size_t skipAfterBytes = SIZE_MAX;
    long skipCount = 0;
    bool skipRaised = false;
    bool skipPending = false;
    std::vector<long> skipsCompleted;   // what the engine reported
    size_t bytesAtSkip = 0;             // audio written when it reported
    // When the first audio arrived (QueryPerformanceCounter ticks, 0 = none).
    LONGLONG firstWriteTicks = 0;

    // IUnknown (stack object: reference counting is a formality)
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(ISpEventSink) || riid == __uuidof(ISpTTSEngineSite)) {
            *ppv = static_cast<ISpTTSEngineSite*>(this);
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    // ISpEventSink
    STDMETHODIMP AddEvents(const SPEVENT* events, ULONG count) override {
        for (ULONG i = 0; events && i < count; ++i) {
            if (events[i].eEventId == SPEI_TTS_BOOKMARK && events[i].lParam)
                marks.push_back({reinterpret_cast<const wchar_t*>(events[i].lParam), events[i].ullAudioStreamOffset});
        }
        return S_OK;
    }
    STDMETHODIMP GetEventInterest(ULONGLONG* p) override {
        if (p) *p = SPFEI_ALL_TTS_EVENTS;
        return S_OK;
    }

    // ISpTTSEngineSite
    STDMETHODIMP_(DWORD) GetActions() override {
        if (bytes >= abortAfterBytes) return SPVES_ABORT;
        if (!skipRaised && bytes >= skipAfterBytes) skipRaised = skipPending = true;
        return skipPending ? SPVES_SKIP : SPVES_CONTINUE;
    }
    STDMETHODIMP Write(const void* buf, ULONG cb, ULONG* written) override {
        if (bytes >= abortAfterBytes) {  // a stopped host takes nothing more
            if (written) *written = 0;
            return S_OK;
        }
        const auto* s = static_cast<const int16_t*>(buf);
        if (!firstWriteTicks && cb) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            firstWriteTicks = now.QuadPart;
        }
        audio.insert(audio.end(), s, s + cb / sizeof(int16_t));
        bytes += cb;
        if (written) *written = cb;
        return S_OK;
    }
    STDMETHODIMP GetRate(long* p) override { if (p) *p = rate; return S_OK; }
    STDMETHODIMP GetVolume(USHORT* p) override { if (p) *p = volume; return S_OK; }
    STDMETHODIMP GetSkipInfo(SPVSKIPTYPE* type, long* count) override {
        if (type) *type = SPVST_SENTENCE;
        if (count) *count = skipCount;
        return S_OK;
    }
    STDMETHODIMP CompleteSkip(long skipped) override {
        skipPending = false;
        skipsCompleted.push_back(skipped);
        bytesAtSkip = bytes;
        return S_OK;
    }
};

struct Engine {
    HMODULE dll = nullptr;
    ISpTTSEngine* tts = nullptr;
    ISpObjectWithToken* withToken = nullptr;
    WAVEFORMATEX fmt{};

    explicit Engine(const wchar_t* langTag, const wchar_t* preset = L"Adam") {
        // The token: Attributes\TGSpeech_LangTag + TGSpeech_Preset.
        HKEY attrs = nullptr;
        const std::wstring attrsKey = std::wstring(kTokenKey) + L"\\Attributes";
        REQUIRE(RegCreateKeyExW(HKEY_CURRENT_USER, attrsKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &attrs, nullptr) == ERROR_SUCCESS);
        auto setStr = [&](const wchar_t* name, const wchar_t* value) {
            RegSetValueExW(attrs, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value),
                           static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
        };
        setStr(L"TGSpeech_LangTag", langTag);
        setStr(L"TGSpeech_Preset", preset);
        RegCloseKey(attrs);

        ISpObjectToken* token = nullptr;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&token))));
        const std::wstring id = std::wstring(L"HKEY_CURRENT_USER\\") + kTokenKey;
        REQUIRE(SUCCEEDED(token->SetId(nullptr, id.c_str(), FALSE)));

        dll = LoadLibraryW(TGSB_SAPI_STAGE_DLL);
        REQUIRE_MESSAGE(dll != nullptr, "could not load the staged TGSpeechSapi.dll");
        using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
        auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(dll, "DllGetClassObject"));
        REQUIRE(getClassObject != nullptr);
        IClassFactory* factory = nullptr;
        REQUIRE(SUCCEEDED(getClassObject(kEngineClsid, IID_IClassFactory, reinterpret_cast<void**>(&factory))));
        REQUIRE(SUCCEEDED(factory->CreateInstance(nullptr, __uuidof(ISpTTSEngine), reinterpret_cast<void**>(&tts))));
        factory->Release();
        REQUIRE(SUCCEEDED(tts->QueryInterface(IID_PPV_ARGS(&withToken))));
        REQUIRE(SUCCEEDED(withToken->SetObjectToken(token)));
        token->Release();

        GUID fmtId{};
        WAVEFORMATEX* wfx = nullptr;
        REQUIRE(SUCCEEDED(tts->GetOutputFormat(&SPDFID_WaveFormatEx, nullptr, &fmtId, &wfx)));
        fmt = *wfx;
        CoTaskMemFree(wfx);
    }

    ~Engine() {
        if (withToken) withToken->Release();
        if (tts) tts->Release();
        // The DLL stays loaded: it caches its runtime in a static, as it
        // does inside a real host process.
    }

    void speak(const std::wstring& text, HostSite& site) {
        SPVTEXTFRAG frag{};
        frag.State.eAction = SPVA_Speak;
        frag.State.Volume = 100;
        frag.pTextStart = text.c_str();
        frag.ulTextLen = static_cast<ULONG>(text.size());
        frag.ulTextSrcOffset = 0;
        REQUIRE(SUCCEEDED(tts->Speak(0, SPDFID_WaveFormatEx, &fmt, &frag, &site)));
    }

    // One Speak() call with a fragment list, as SAPI builds it from XML
    // markup: text, bookmarks (the text is the mark), spelled text, and the
    // rate and volume a fragment carries from <rate> and <volume>, and the
    // length of a <silence>.
    struct Frag {
        SPVACTIONS action;
        std::wstring text;
        long rateAdj = 0;
        ULONG volume = 100;
        ULONG silenceMs = 0;
    };
    void speak(const std::vector<Frag>& frags, HostSite& site) {
        std::vector<SPVTEXTFRAG> list(frags.size());
        ULONG offset = 0;
        for (size_t i = 0; i < frags.size(); ++i) {
            list[i].pNext = i + 1 < frags.size() ? &list[i + 1] : nullptr;
            list[i].State.eAction = frags[i].action;
            list[i].State.RateAdj = frags[i].rateAdj;
            list[i].State.Volume = frags[i].volume;
            list[i].State.SilenceMSecs = frags[i].silenceMs;
            list[i].pTextStart = frags[i].text.c_str();
            list[i].ulTextLen = static_cast<ULONG>(frags[i].text.size());
            list[i].ulTextSrcOffset = offset;
            offset += list[i].ulTextLen + 1;
        }
        REQUIRE(SUCCEEDED(tts->Speak(0, SPDFID_WaveFormatEx, &fmt, list.data(), &site)));
    }

    size_t msToBytes(double ms) const {
        return static_cast<size_t>(ms * fmt.nSamplesPerSec / 1000.0) * sizeof(int16_t);
    }
};

// The pitch of `a` every 10 ms, in Hz, 0 where it is not voiced: the shortest
// period with a strong autocorrelation over 40 ms, between 60 and 400 Hz.
std::vector<double> pitchTrack(const std::vector<int16_t>& a, int sampleRate) {
    std::vector<double> f0;
    const int win = sampleRate * 40 / 1000, hop = sampleRate / 100;
    const int minLag = sampleRate / 400, maxLag = sampleRate / 60;
    std::vector<double> r(maxLag + 1);
    for (size_t start = 0; start + win + maxLag < a.size(); start += hop) {
        const int16_t* x = a.data() + start;
        double energy = 0.0;
        for (int i = 0; i < win; ++i) energy += static_cast<double>(x[i]) * x[i];
        double best = 0.0;
        if (energy / win > 150.0 * 150.0) {
            for (int lag = minLag; lag <= maxLag; ++lag) {
                double num = 0.0, den = 0.0;
                for (int i = 0; i < win; ++i) {
                    num += static_cast<double>(x[i]) * x[i + lag];
                    den += static_cast<double>(x[i + lag]) * x[i + lag];
                }
                r[lag] = num / std::sqrt(energy * den + 1.0);
                best = std::max(best, r[lag]);
            }
        }
        double hz = 0.0;
        if (best > 0.7) {
            for (int lag = minLag + 1; lag < maxLag; ++lag) {
                if (r[lag] >= 0.92 * best && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1]) {
                    hz = static_cast<double>(sampleRate) / lag;
                    break;
                }
            }
        }
        f0.push_back(hz);
    }
    return f0;
}

// How far two renders of one text are apart in pitch: the upper quartile of
// the difference in Hz over the steps voiced in both (not the mean, so that
// a step or two where the tracker lands an octave off does not count).
// Renders with the same settings are within a fraction of a hertz of each
// other.
double pitchDistance(const std::vector<double>& a, const std::vector<double>& b) {
    std::vector<double> diff;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        if (a[i] > 0.0 && b[i] > 0.0) diff.push_back(std::fabs(a[i] - b[i]));
    }
    REQUIRE(diff.size() >= 50);
    std::sort(diff.begin(), diff.end());
    return diff[diff.size() * 3 / 4];
}

// How bright `a` is: the energy of its sample-to-sample differences over its
// energy.  The voice source's spectral tilt moves it a long way.
double brightness(const std::vector<int16_t>& a) {
    double diff = 0.0, total = 1.0;
    for (size_t i = 1; i < a.size(); ++i) {
        const double d = static_cast<double>(a[i]) - a[i - 1];
        diff += d * d;
        total += static_cast<double>(a[i]) * a[i];
    }
    return diff / total;
}

// First sample whose magnitude reaches `level`, or size() when none does.
size_t onset(const std::vector<int16_t>& a, int level) {
    for (size_t i = 0; i < a.size(); ++i)
        if (std::abs(static_cast<int>(a[i])) >= level) return i;
    return a.size();
}

int peakIn(const std::vector<int16_t>& a, size_t from, size_t to) {
    int peak = 0;
    for (size_t i = from; i < std::min(to, a.size()); ++i)
        peak = std::max(peak, std::abs(static_cast<int>(a[i])));
    return peak;
}

struct ComScope {
    ComScope() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ComScope() {
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\TGSpeechBoxTests");
        CoUninitialize();
    }
};

const std::wstring kLong =
    L"Recycle Bin, this is a long description that keeps going so that the screen "
    L"reader can cut it off part way through, the way tabbing past an item does";

}  // namespace
