#include <juce_audio_utils/juce_audio_utils.h>
#include <windows.h>
#include <commctrl.h>
#include <tlhelp32.h>
#include <map>
#include <set>

// ===== The external app window (lives as long as the plugin instance) =====
struct HostedApp
{
    HWND window = nullptr;
    LONG_PTR style = 0, exStyle = 0;
    RECT rect {};

    DWORD pid = 0;
    juce::String exeName;
    std::set<HWND> before;
    juce::uint32 deadline = 0;

    bool alive() const     { return window != nullptr && IsWindow (window); }
    bool searching() const { return deadline != 0; }

    static bool isCandidate (HWND h)
    {
        RECT r {};
        GetWindowRect (h, &r);
        return IsWindowVisible (h) && GetWindow (h, GW_OWNER) == nullptr
            && (GetWindowLongPtr (h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) == 0
            && r.right - r.left > 200 && r.bottom - r.top > 150;
    }

    static juce::String processName (DWORD id)
    {
        wchar_t path[MAX_PATH] {};
        DWORD size = MAX_PATH;
        if (auto p = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id))
        {
            QueryFullProcessImageNameW (p, 0, path, &size);
            CloseHandle (p);
        }
        return juce::File (juce::String (path)).getFileName();
    }

    bool isOurChild (DWORD id) const
    {
        auto snap = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        std::map<DWORD, DWORD> parents;
        PROCESSENTRY32W e {};
        e.dwSize = sizeof (e);
        for (BOOL ok = Process32FirstW (snap, &e); ok; ok = Process32NextW (snap, &e))
            parents[e.th32ProcessID] = e.th32ParentProcessID;
        CloseHandle (snap);

        for (int depth = 0; depth < 8 && id != 0; ++depth)
        {
            if (id == pid) return true;
            id = parents.count (id) ? parents[id] : 0;
        }
        return false;
    }

    juce::String launch (const juce::File& exe, const juce::String& args)
    {
        release();
        before.clear();
        EnumWindows ([] (HWND h, LPARAM p) -> BOOL
        {
            if (IsWindowVisible (h)) reinterpret_cast<std::set<HWND>*> (p)->insert (h);
            return TRUE;
        }, reinterpret_cast<LPARAM> (&before));

        const juce::String command = "\"" + exe.getFullPathName() + "\" " + args;
        std::wstring mutableCommand (command.toWideCharPointer());
        auto folder = exe.getParentDirectory().getFullPathName();

        STARTUPINFOW si {};
        si.cb = sizeof (si);
        PROCESS_INFORMATION pi {};
        if (! CreateProcessW (nullptr, mutableCommand.data(), nullptr, nullptr, FALSE, 0,
                              nullptr, folder.toWideCharPointer(), &si, &pi))
            return "Launch failed, Windows error " + juce::String ((int) GetLastError());

        pid = pi.dwProcessId;
        exeName = exe.getFileName();
        CloseHandle (pi.hThread);
        CloseHandle (pi.hProcess);
        deadline = juce::Time::getMillisecondCounter() + 20000;
        return "Waiting for the app window...";
    }

    bool poll() // true once the window is found
    {
        if (! searching()) return false;
        EnumWindows ([] (HWND h, LPARAM p) -> BOOL
        {
            auto& self = *reinterpret_cast<HostedApp*> (p);
            if (self.before.count (h) || ! isCandidate (h)) return TRUE;
            DWORD id = 0;
            GetWindowThreadProcessId (h, &id);
            if (id == GetCurrentProcessId()) return TRUE;
            if (self.isOurChild (id) || processName (id).equalsIgnoreCase (self.exeName))
            {
                self.window = h;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM> (this));

        if (alive())
        {
            if (IsZoomed (window)) ShowWindow (window, SW_RESTORE);
            style = GetWindowLongPtr (window, GWL_STYLE);
            exStyle = GetWindowLongPtr (window, GWL_EXSTYLE);
            GetWindowRect (window, &rect);
            deadline = 0;
            return true;
        }
        if (juce::Time::getMillisecondCounter() > deadline) deadline = 0;
        return false;
    }

    void attach (HWND parent)
    {
        if (! alive() || GetParent (window) == parent) return;
        SetWindowLongPtr (window, GWL_STYLE,
                          (style & ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME)) | WS_CHILD);
        SetParent (window, parent);
    }

    void detach() // take the window out, hidden, so the DAW cannot destroy it
    {
        if (! alive() || (GetWindowLongPtr (window, GWL_STYLE) & WS_CHILD) == 0) return;
        ShowWindow (window, SW_HIDE);
        SetParent (window, nullptr);
        SetWindowLongPtr (window, GWL_STYLE, style & ~WS_VISIBLE);
        SetWindowLongPtr (window, GWL_EXSTYLE, exStyle);
    }

    void release() // give the app back to the desktop (never kills it)
    {
        detach();
        if (alive())
        {
            SetWindowPos (window, nullptr, rect.left, rect.top, rect.right - rect.left,
                          rect.bottom - rect.top, SWP_NOZORDER | SWP_FRAMECHANGED);
            ShowWindow (window, SW_SHOW);
        }
        window = nullptr;
        deadline = 0;
    }
};

// ===== Processor: audio passes through untouched =====
class Processor : public juce::AudioProcessor, private juce::Timer
{
public:
    Processor() : AudioProcessor (BusesProperties()
                      .withInput ("In", juce::AudioChannelSet::stereo())
                      .withOutput ("Out", juce::AudioChannelSet::stereo())) { startTimerHz (30); }
    ~Processor() override { stopTimer(); app.release(); }

    // Sends a marker at the current song position to Blender
    void addMarker() { markerTime = seconds.load(); ++markerId; }

    HostedApp app;
    juce::String exePath, args;

    const juce::String getName() const override { return "AppHost"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        level = buffer.getMagnitude (0, buffer.getNumSamples());

        if (auto* head = getPlayHead())
            if (auto pos = head->getPosition())
            {
                if (auto v = pos->getBpm())           bpm = *v;
                if (auto v = pos->getTimeInSeconds()) seconds = *v;
                if (auto v = pos->getTimeSignature()) { num = v->numerator; den = v->denominator; }
                playing = pos->getIsPlaying();
            }
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor() override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    // Settings are saved with the project. Nothing launches until you press Launch.
    void getStateInformation (juce::MemoryBlock& data) override
    {
        juce::XmlElement xml ("AppHost");
        xml.setAttribute ("exe", exePath);
        xml.setAttribute ("args", args);
        copyXmlToBinary (xml, data);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
        {
            exePath = xml->getStringAttribute ("exe");
            args = xml->getStringAttribute ("args");
        }
    }

private:
    // FL Studio data, sent to Blender on this computer only (127.0.0.1)
    void timerCallback() override
    {
        const auto msg = "{\"bpm\":" + juce::String (bpm.load(), 3)
                       + ",\"seconds\":" + juce::String (seconds.load(), 4)
                       + ",\"playing\":" + juce::String (playing.load() ? 1 : 0)
                       + ",\"num\":" + juce::String (num.load())
                       + ",\"den\":" + juce::String (den.load())
                       + ",\"level\":" + juce::String (level.load(), 4)
                       + ",\"marker\":" + juce::String (markerId)
                       + ",\"markerTime\":" + juce::String (markerTime, 4) + "}";
        socket.write ("127.0.0.1", 9123, msg.toRawUTF8(), (int) msg.getNumBytesAsUTF8());
    }

    juce::DatagramSocket socket;
    std::atomic<double> bpm { 120.0 }, seconds { 0.0 };
    std::atomic<float> level { 0.0f };
    std::atomic<bool> playing { false };
    std::atomic<int> num { 4 }, den { 4 };
    int markerId = 0;
    double markerTime = 0.0;
};

// ===== Editor =====
class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor (Processor& p) : AudioProcessorEditor (p), proc (p)
    {
        for (auto* c : std::initializer_list<juce::Component*> { &browse, &launch, &release, &marker, &argsBox, &status })
            addAndMakeVisible (c);

        argsBox.setTextToShowWhenEmpty ("Arguments (optional)", juce::Colours::grey);
        argsBox.setText (proc.args, false);
        argsBox.onTextChange = [this] { proc.args = argsBox.getText(); };
        status.setText (proc.exePath, juce::dontSendNotification);

        browse.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Choose an app", juce::File (proc.exePath), "*.exe");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this] (const juce::FileChooser& fc)
                {
                    if (fc.getResult() == juce::File()) return;
                    proc.exePath = fc.getResult().getFullPathName();
                    status.setText (proc.exePath, juce::dontSendNotification);
                });
        };
        launch.onClick = [this]
        {
            juce::File exe (proc.exePath);
            status.setText (exe.existsAsFile() ? proc.app.launch (exe, proc.args) : "Choose an exe first",
                            juce::dontSendNotification);
        };
        release.onClick = [this] { proc.app.release(); };
        marker.onClick = [this] { proc.addMarker(); };

        setResizable (true, true);
        setResizeLimits (500, 300, 2560, 1440);
        setSize (1000, 650);
        startTimerHz (10);
    }

    ~Editor() override
    {
        stopTimer();
        proc.app.detach();
        unhook();
    }

    void paint (juce::Graphics& g) override { g.fillAll (juce::Colour (0xff202225)); }

    void resized() override
    {
        auto top = getLocalBounds().removeFromTop (barHeight).reduced (4);
        browse.setBounds (top.removeFromLeft (90));
        launch.setBounds (top.removeFromLeft (90));
        release.setBounds (top.removeFromLeft (90));
        marker.setBounds (top.removeFromLeft (80));
        argsBox.setBounds (top.removeFromLeft (top.getWidth() / 2).reduced (4, 0));
        status.setBounds (top);
        place();
    }

private:
    static constexpr int barHeight = 36;

    // WM_DESTROY reaches the parent before its children are destroyed
    static LRESULT CALLBACK parentProc (HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref)
    {
        if (msg == WM_DESTROY)
        {
            auto* self = reinterpret_cast<Editor*> (ref);
            self->proc.app.detach();
            RemoveWindowSubclass (h, parentProc, id);
            self->hooked = nullptr;
        }
        return DefSubclassProc (h, msg, w, l);
    }

    void unhook()
    {
        if (hooked != nullptr) RemoveWindowSubclass (hooked, parentProc, (UINT_PTR) this);
        hooked = nullptr;
    }

    void timerCallback() override
    {
        const bool wasSearching = proc.app.searching();
        if (proc.app.poll())
            status.setText ("Running: " + proc.app.exeName, juce::dontSendNotification);
        else if (wasSearching && ! proc.app.searching())
            status.setText ("No window found (see README)", juce::dontSendNotification);
        place();
    }

    void place()
    {
        auto* peer = getPeer();
        if (peer == nullptr || ! proc.app.alive()) return;

        auto parent = (HWND) peer->getNativeHandle();
        if (hooked != parent)
        {
            unhook();
            if (! SetWindowSubclass (parent, parentProc, (UINT_PTR) this, (DWORD_PTR) this)) return;
            hooked = parent;
        }
        proc.app.attach (parent);

        auto area = getTopLevelComponent()->getLocalArea (this, getLocalBounds().withTrimmedTop (barHeight));
        const auto s = peer->getPlatformScaleFactor();
        const int x = juce::roundToInt (area.getX() * s),     y = juce::roundToInt (area.getY() * s);
        const int w = juce::roundToInt (area.getWidth() * s), h = juce::roundToInt (area.getHeight() * s);

        RECT now {};
        GetWindowRect (proc.app.window, &now);
        MapWindowPoints (nullptr, parent, reinterpret_cast<POINT*> (&now), 2);
        if (now.left != x || now.top != y || now.right - now.left != w || now.bottom - now.top != h
             || ! IsWindowVisible (proc.app.window))
            SetWindowPos (proc.app.window, HWND_TOP, x, y, w, h,
                          SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
    }

    Processor& proc;
    HWND hooked = nullptr;
    juce::TextButton browse { "Browse..." }, launch { "Launch" }, release { "Release" }, marker { "Marker" };
    juce::TextEditor argsBox;
    juce::Label status;
    std::unique_ptr<juce::FileChooser> chooser;
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
