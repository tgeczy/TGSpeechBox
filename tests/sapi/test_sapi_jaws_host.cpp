// The engine behind Windows' own SpVoice, used the way JAWS uses a voice.
//
// What JAWS does, as observed by the maintainer: it speaks with asynchronous
// Speak calls of XML, one chunk after another, without waiting for a chunk to
// end; it writes bookmarks, pitch, rate, volume and silence tags into the
// text, and its tags persist from one call to the next; and it stops with a
// call of its own, no text and SPF_PURGEBEFORESPEAK, never with a purge in
// the call that speaks.
//
// The other tests call the engine directly.  Here SAPI itself parses the XML
// and runs the queue, so the fragments are the ones a JAWS user's voice gets.
// The voice writes into memory: nothing is heard, and nothing waits for a
// sound card.

#include "sapi_engine_under_test.h"

#include <memory>

namespace {

// The voice token SpVoice is given.  SAPI's own token object creates an
// engine only for a voice in Windows' speech settings, and a test has no
// business there, so this one answers CreateInstance with the staged DLL's
// class factory and leaves everything else to the real token.
class StagedVoiceToken : public ISpObjectToken {
public:
    StagedVoiceToken(ISpObjectToken* token, IClassFactory* factory) : t_(token), factory_(factory) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid != IID_IUnknown && riid != __uuidof(ISpDataKey) && riid != __uuidof(ISpObjectToken)) {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        *ppv = static_cast<ISpObjectToken*>(this);
        return S_OK;
    }
    // Lives as long as the JawsVoice that holds it.
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP CreateInstance(IUnknown*, DWORD, REFIID riid, void** ppv) override {
        const HRESULT hr = factory_->CreateInstance(nullptr, riid, ppv);
        if (FAILED(hr)) return hr;
        ISpObjectWithToken* with = nullptr;
        if (SUCCEEDED(static_cast<IUnknown*>(*ppv)->QueryInterface(IID_PPV_ARGS(&with)))) {
            with->SetObjectToken(t_);
            with->Release();
        }
        return S_OK;
    }

    STDMETHODIMP SetData(LPCWSTR n, ULONG cb, const BYTE* d) override { return t_->SetData(n, cb, d); }
    STDMETHODIMP GetData(LPCWSTR n, ULONG* cb, BYTE* d) override { return t_->GetData(n, cb, d); }
    STDMETHODIMP SetStringValue(LPCWSTR n, LPCWSTR v) override { return t_->SetStringValue(n, v); }
    STDMETHODIMP GetStringValue(LPCWSTR n, LPWSTR* v) override { return t_->GetStringValue(n, v); }
    STDMETHODIMP SetDWORD(LPCWSTR n, DWORD v) override { return t_->SetDWORD(n, v); }
    STDMETHODIMP GetDWORD(LPCWSTR n, DWORD* v) override { return t_->GetDWORD(n, v); }
    STDMETHODIMP OpenKey(LPCWSTR n, ISpDataKey** k) override { return t_->OpenKey(n, k); }
    STDMETHODIMP CreateKey(LPCWSTR n, ISpDataKey** k) override { return t_->CreateKey(n, k); }
    STDMETHODIMP DeleteKey(LPCWSTR n) override { return t_->DeleteKey(n); }
    STDMETHODIMP DeleteValue(LPCWSTR n) override { return t_->DeleteValue(n); }
    STDMETHODIMP EnumKeys(ULONG i, LPWSTR* n) override { return t_->EnumKeys(i, n); }
    STDMETHODIMP EnumValues(ULONG i, LPWSTR* n) override { return t_->EnumValues(i, n); }
    STDMETHODIMP SetId(LPCWSTR c, LPCWSTR id, BOOL make) override { return t_->SetId(c, id, make); }
    STDMETHODIMP GetId(LPWSTR* id) override { return t_->GetId(id); }
    STDMETHODIMP GetCategory(ISpObjectTokenCategory** c) override { return t_->GetCategory(c); }
    STDMETHODIMP GetStorageFileName(REFCLSID c, LPCWSTR v, LPCWSTR f, ULONG n, LPWSTR* p) override { return t_->GetStorageFileName(c, v, f, n, p); }
    STDMETHODIMP RemoveStorageFileName(REFCLSID c, LPCWSTR v, BOOL d) override { return t_->RemoveStorageFileName(c, v, d); }
    STDMETHODIMP Remove(const CLSID* c) override { return t_->Remove(c); }
    STDMETHODIMP IsUISupported(LPCWSTR u, void* d, ULONG n, IUnknown* o, BOOL* s) override { return t_->IsUISupported(u, d, n, o, s); }
    STDMETHODIMP DisplayUI(HWND w, LPCWSTR t, LPCWSTR u, void* d, ULONG n, IUnknown* o) override { return t_->DisplayUI(w, t, u, d, n, o); }
    STDMETHODIMP MatchesAttributes(LPCWSTR a, BOOL* m) override { return t_->MatchesAttributes(a, m); }

private:
    ISpObjectToken* t_;
    IClassFactory* factory_;
};

class JawsVoice {
public:
    struct Mark { std::wstring name; ULONGLONG offset; };

    explicit JawsVoice(const wchar_t* langTag) : engine_(langTag), fmt(engine_.fmt) {
        // SpVoice wants to know which language a voice speaks.
        HKEY attrs = nullptr;
        const std::wstring attrsKey = std::wstring(kTokenKey) + L"\\Attributes";
        REQUIRE(RegCreateKeyExW(HKEY_CURRENT_USER, attrsKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &attrs, nullptr) == ERROR_SUCCESS);
        RegSetValueExW(attrs, L"Language", 0, REG_SZ, reinterpret_cast<const BYTE*>(L"409"), 4 * sizeof(wchar_t));
        RegCloseKey(attrs);

        using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
        auto getClassObject = reinterpret_cast<GetClassObjectFn>(GetProcAddress(engine_.dll, "DllGetClassObject"));
        REQUIRE(SUCCEEDED(getClassObject(kEngineClsid, IID_IClassFactory, reinterpret_cast<void**>(&factory_))));
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_SpObjectToken, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&realToken_))));
        REQUIRE(SUCCEEDED(realToken_->SetId(nullptr, (std::wstring(L"HKEY_CURRENT_USER\\") + kTokenKey).c_str(), FALSE)));
        token_ = std::make_unique<StagedVoiceToken>(realToken_, factory_);
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&voice_))));
        REQUIRE(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &memory_)));
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&stream_))));
        REQUIRE(SUCCEEDED(stream_->SetBaseStream(memory_, SPDFID_WaveFormatEx, &fmt)));
        REQUIRE(SUCCEEDED(voice_->SetOutput(stream_, TRUE)));
        REQUIRE(SUCCEEDED(voice_->SetVoice(token_.get())));
        const ULONGLONG events = SPFEI(SPEI_TTS_BOOKMARK);
        REQUIRE(SUCCEEDED(voice_->SetInterest(events, events)));
    }
    ~JawsVoice() {
        voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
        voice_->Release();
        stream_->Release();
        memory_->Release();
        realToken_->Release();
        factory_->Release();
    }

    // One chunk, queued; the call returns at once.
    void chunk(const std::wstring& xml) {
        const HRESULT hr = voice_->Speak(xml.c_str(), SPF_ASYNC | SPF_IS_XML | SPF_PERSIST_XML, nullptr);
        REQUIRE_MESSAGE(SUCCEEDED(hr), "Speak returned " << static_cast<long>(hr));
    }
    void stop() { REQUIRE(SUCCEEDED(voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr))); }
    void waitUntilDone() { REQUIRE(voice_->WaitUntilDone(20000) == S_OK); }

    // Everything written since the last call, once the queue is empty.
    std::vector<int16_t> heard() {
        waitUntilDone();
        STATSTG st{};
        REQUIRE(SUCCEEDED(memory_->Stat(&st, STATFLAG_NONAME)));
        const size_t samples = static_cast<size_t>(st.cbSize.QuadPart) / sizeof(int16_t);
        HGLOBAL mem = nullptr;
        REQUIRE(SUCCEEDED(GetHGlobalFromStream(memory_, &mem)));
        const auto* p = static_cast<const int16_t*>(GlobalLock(mem));
        std::vector<int16_t> out(p + taken_, p + samples);
        GlobalUnlock(mem);
        taken_ = samples;
        return out;
    }
    std::vector<int16_t> say(const std::wstring& xml) {
        chunk(xml);
        return heard();
    }
    std::vector<Mark> marks() {
        std::vector<Mark> out;
        SPEVENT ev{};
        ULONG got = 0;
        while (voice_->GetEvents(1, &ev, &got) == S_OK && got) {
            if (ev.eEventId == SPEI_TTS_BOOKMARK) {
                out.push_back({reinterpret_cast<const wchar_t*>(ev.lParam), ev.ullAudioStreamOffset});
                CoTaskMemFree(reinterpret_cast<void*>(ev.lParam));
            }
        }
        return out;
    }

private:
    Engine engine_;
    IClassFactory* factory_ = nullptr;
    ISpObjectToken* realToken_ = nullptr;
    std::unique_ptr<StagedVoiceToken> token_;
    ISpVoice* voice_ = nullptr;
    IStream* memory_ = nullptr;
    ISpStream* stream_ = nullptr;
    size_t taken_ = 0;

public:
    WAVEFORMATEX fmt;
};

// The median pitch of the voiced steps in a part of `a` (fractions of it).
double medianPitch(const std::vector<int16_t>& a, int sampleRate, double from = 0.0, double to = 1.0) {
    const std::vector<int16_t> part(a.begin() + static_cast<size_t>(a.size() * from),
                                    a.begin() + static_cast<size_t>(a.size() * to));
    std::vector<double> voiced;
    for (double hz : pitchTrack(part, sampleRate)) if (hz > 0.0) voiced.push_back(hz);
    REQUIRE(voiced.size() >= 5);
    std::sort(voiced.begin(), voiced.end());
    return voiced[voiced.size() / 2];
}

double rms(const std::vector<int16_t>& a) {
    double sum = 0.0;
    for (int16_t s : a) sum += static_cast<double>(s) * s;
    return std::sqrt(sum / (a.size() + 1.0));
}

}  // namespace

TEST_CASE("JAWS: a pitch, rate or volume tag inside a text is heard where it stands") {
    ComScope com;
    JawsVoice jaws(L"en-us");
    const int sr = static_cast<int>(jaws.fmt.nSamplesPerSec);
    const std::wstring a = L"Morning along the river", b = L"many animals were running";

    SUBCASE("pitch") {
        const double low = medianPitch(jaws.say(b), sr);
        const double high = medianPitch(jaws.say(L"<pitch absmiddle=\"6\">" + b + L"</pitch>"), sr);
        REQUIRE(high > low * 1.2);
        const auto both = jaws.say(a + L" <pitch absmiddle=\"6\">" + b + L"</pitch>");
        const double first = medianPitch(both, sr, 0.0, 0.4), second = medianPitch(both, sr, 0.6, 1.0);
        MESSAGE("alone: " << low << " Hz, raised " << high << " Hz; in one text: " << first << " then " << second);
        CHECK(second > first * 1.15);
        // And back down where the tag ends.
        const auto back = jaws.say(L"<pitch absmiddle=\"6\">" + b + L"</pitch> " + a);
        CHECK(medianPitch(back, sr, 0.6, 1.0) * 1.15 < medianPitch(back, sr, 0.0, 0.4));
    }
    SUBCASE("rate") {
        const size_t plain = jaws.say(a + L" " + b).size();
        const size_t fast = jaws.say(L"<rate absspeed=\"5\">" + a + L" " + b + L"</rate>").size();
        const size_t half = jaws.say(a + L" <rate absspeed=\"5\">" + b + L"</rate>").size();
        MESSAGE("samples: " << plain << " plain, " << fast << " fast, " << half << " with the second half fast");
        CHECK(half < plain * 0.95);
        CHECK(half > fast * 1.05);
    }
    SUBCASE("volume") {
        const auto both = jaws.say(a + L" <volume level=\"30\">" + b + L"</volume>");
        const std::vector<int16_t> first(both.begin(), both.begin() + both.size() * 4 / 10);
        const std::vector<int16_t> second(both.begin() + both.size() * 6 / 10, both.end());
        MESSAGE("rms " << rms(first) << " then " << rms(second));
        CHECK(rms(second) < rms(first) * 0.6);
    }
}

// Straight to the engine, where the site can ask for a skip and the lengths
// are exact: what a change of voice inside a text does not change.
TEST_CASE("a change of voice inside a sentence does not make it two") {
    ComScope com;
    Engine engine(L"en-us");
    const std::wstring rest = L"The second sentence is here. Third one.";
    auto samples = [&](const std::vector<Engine::Frag>& frags) {
        HostSite site;
        engine.speak(frags, site);
        return static_cast<double>(site.audio.size());
    };

    SUBCASE("a skip of one sentence passes over all of it") {
        const double lenRest = samples({{SPVA_Speak, rest}});
        HostSite site;
        site.skipAfterBytes = engine.msToBytes(20.0);
        site.skipCount = 1;
        engine.speak({{SPVA_Speak, L"The first"}, {SPVA_Speak, L"sentence", 0, 60}, {SPVA_Speak, L"is this one. " + rest}}, site);
        REQUIRE(site.skipsCompleted.size() == 1);
        CHECK(site.skipsCompleted[0] == 1);
        CHECK(static_cast<double>(site.bytes - site.bytesAtSkip) / sizeof(int16_t) == doctest::Approx(lenRest).epsilon(0.02));
    }
    SUBCASE("a full stop after the changed word still ends the sentence") {
        // The stop is in the fragment after the change; the pause it makes is
        // kept, and no sentence of a lone stop is made of it.
        const double apart = samples({{SPVA_Speak, L"Look at this", 0, 60}, {SPVA_Speak, L". Then go."}});
        const double together = samples({{SPVA_Speak, L"Look at this.", 0, 60}, {SPVA_Speak, L" Then go."}});
        CHECK(apart == doctest::Approx(together).epsilon(0.01));
    }
    SUBCASE("a stop that starts the changed word is part of the word") {
        // ".NET": with a space before it nothing can be taken off its start.
        const double word = samples({{SPVA_Speak, L"We use"}, {SPVA_Speak, L".NET here.", 0, 60}});
        const double spaced = samples({{SPVA_Speak, L"We use"}, {SPVA_Speak, L" .NET here.", 0, 60}});
        CHECK(word == doctest::Approx(spaced).epsilon(0.01));
    }
    SUBCASE("white space in another voice changes nothing") {
        const double marked = samples({{SPVA_Speak, L"One two"}, {SPVA_Speak, L" ", 0, 60}, {SPVA_Speak, L"three four."}});
        CHECK(marked == samples({{SPVA_Speak, L"One two three four."}}));
    }
    SUBCASE("the same voice all through is one piece") {
        const double marked = samples({{SPVA_Speak, L"One two", 2, 60}, {SPVA_Bookmark, L"1"}, {SPVA_Speak, L"three four.", 2, 60}});
        CHECK(marked == samples({{SPVA_Speak, L"One two three four.", 2, 60}}));
    }
}

TEST_CASE("a one-letter word in another voice is a word, not the name of a letter") {
    ComScope com;
    Engine engine(L"es-mx");
    auto samples = [&](const std::vector<Engine::Frag>& frags) {
        HostSite site;
        engine.speak(frags, site);
        return static_cast<double>(site.audio.size());
    };
    // "y" on its own is "i griega"; in "Juan y María" it is "i".
    const double word = samples({{SPVA_Speak, L"Juan"}, {SPVA_Speak, L"y", 0, 60}, {SPVA_Speak, L"Mar\u00EDa."}});
    const double named = samples({{SPVA_Speak, L"Juan"}, {SPVA_Speak, L"i griega", 0, 60}, {SPVA_Speak, L"Mar\u00EDa."}});
    MESSAGE(word << " samples, with the letter's name " << named);
    CHECK(word < named * 0.9);
}

TEST_CASE("JAWS: tags that persist reach the calls after them") {
    ComScope com;
    JawsVoice jaws(L"en-us");
    const int sr = static_cast<int>(jaws.fmt.nSamplesPerSec);
    const std::wstring text = L"many animals were running";
    const double normal = medianPitch(jaws.say(text), sr);
    jaws.say(L"<pitch absmiddle=\"6\"/>" + text);
    const double later = medianPitch(jaws.say(text), sr);
    const double again = medianPitch(jaws.say(L"<pitch absmiddle=\"0\"/>" + text), sr);
    MESSAGE(normal << " Hz, after a persisted tag " << later << ", set back " << again);
    CHECK(later > normal * 1.2);
    CHECK(again == doctest::Approx(normal).epsilon(0.05));
}

TEST_CASE("JAWS: bookmarks between words come back in order and do not cut the sentence up") {
    ComScope com;
    JawsVoice jaws(L"en-us");
    const std::wstring words[] = {L"The", L"quick", L"brown", L"fox", L"jumps", L"over", L"the", L"lazy", L"dog."};
    std::wstring plain, marked = L"<pitch absmiddle=\"2\"/><rate absspeed=\"2\"/><volume level=\"90\"/>";
    for (size_t i = 0; i < 9; ++i) {
        plain += words[i] + std::wstring(L" ");
        marked += L"<bookmark mark=\"" + std::to_wstring(i + 1) + L"\"/>" + words[i] + L" ";
    }
    const size_t withMarks = jaws.say(marked).size();
    const auto marks = jaws.marks();
    const size_t without = jaws.say(plain).size();   // the tags persist, so the same voice
    MESSAGE(withMarks << " samples with the marks, " << without << " without");
    CHECK(withMarks == doctest::Approx(static_cast<double>(without)).epsilon(0.02));
    REQUIRE(marks.size() == 9);
    for (size_t i = 0; i < 9; ++i) CHECK(marks[i].name == std::to_wstring(i + 1));
    for (size_t i = 1; i < 9; ++i) CHECK(marks[i].offset > marks[i - 1].offset);
}

TEST_CASE("JAWS: chunks queued without waiting are all spoken, as they are one at a time") {
    ComScope com;
    JawsVoice jaws(L"en-us");
    const std::wstring chunks[] = {L"The first chunk of a long document, ", L"which goes on here ", L"and ends in this one."};
    size_t apart = 0;
    for (const auto& c : chunks) apart += jaws.say(c).size();
    for (const auto& c : chunks) jaws.chunk(L"<bookmark mark=\"1\"/>" + c);
    const size_t queued = jaws.heard().size();
    MESSAGE(apart << " samples one at a time, " << queued << " queued");
    CHECK(queued == doctest::Approx(static_cast<double>(apart)).epsilon(0.01));
    CHECK(jaws.marks().size() == 3);
}

TEST_CASE("JAWS: a stop is a call of its own, drops the queue at once and leaves nothing behind") {
    ComScope com;
    JawsVoice jaws(L"en-us");
    const size_t ok = jaws.say(L"OK").size();
    LARGE_INTEGER hz, before, after;
    QueryPerformanceFrequency(&hz);
    double worst = 0.0;
    for (int round = 0; round < 10; ++round) {
        for (int i = 0; i < 40; ++i) jaws.chunk(L"<bookmark mark=\"" + std::to_wstring(i) + L"\"/>" + kLong);
        Sleep(5 + round * 3);   // somewhere inside one of them
        QueryPerformanceCounter(&before);
        jaws.stop();
        QueryPerformanceCounter(&after);
        worst = std::max(worst, 1000.0 * (after.QuadPart - before.QuadPart) / hz.QuadPart);
        jaws.heard();
        const auto marks = jaws.marks();
        CHECK_MESSAGE(marks.size() < 40, "the whole queue was spoken before the stop: the test is too slow to stop anything");
        // The next item is that item and nothing else.
        CHECK(jaws.say(L"OK").size() == doctest::Approx(static_cast<double>(ok)).epsilon(0.03));
    }
    MESSAGE("the slowest stop took " << worst << " ms");
    CHECK(worst < 100.0);
}
