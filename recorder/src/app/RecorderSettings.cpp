#include "RecorderSettings.h"
#include "storage/RecorderFileWrite.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <limits>
#include <set>

namespace gocue::recorder
{
namespace
{
juce::String ko(const char* text) { return juce::String::fromUTF8(text); }
juce::String key(const char* prefix, size_t index) { return juce::String(prefix) + juce::String(static_cast<int>(index)); }
juce::String encode(const UserSettings& s)
{
    juce::PropertySet p; p.setValue("schemaVersion", 1); p.setValue("productId", ProductIdentity::internalId());
    p.setValue("asioDeviceId", s.asioDeviceId); p.setValue("bufferSize", s.bufferSize); p.setValue("preferredSampleRate", static_cast<juce::int64>(s.preferredSampleRate));
    p.setValue("audioDefaultsApplied", s.audioDefaultsApplied);
    for (size_t i = 0; i < 2; ++i)
    {
        p.setValue(key("cameraEnabled", i), s.cameraEnabled[i]); p.setValue(key("cameraDeviceId", i), s.cameraDeviceIds[i]); p.setValue(key("cameraMode", i), s.cameraModes[i]);
        p.setValue(key("calibrationCameraDeviceId", i), s.calibration.cameraDeviceIds[i]); p.setValue(key("calibrationCameraMode", i), s.calibration.cameraModes[i]);
        p.setValue(key("cameraOffsetSamples", i), static_cast<juce::int64>(s.calibration.cameraOffsetSamples[i]));
        p.setValue(key("cameraRotation", i), s.cameraRotation[i]);
    }
    juce::Array<juce::var> inputs; for (const int input : s.physicalInputs) inputs.add(input);
    p.setValue("physicalInputs", juce::JSON::toString(inputs, true));
    for (size_t i = 0; i < 8; ++i)
    { p.setValue(key("microphoneName", i), s.microphoneNames[i]); p.setValue(key("microphoneArmed", i), s.microphoneArmed[i]); p.setValue(key("stereoSlot", i), s.stereoSlots[i]); }
    p.setValue("outputMono", s.output.mono); p.setValue("outputLeft", s.output.left); p.setValue("outputRight", s.output.right); p.setValue("outputMonoChannel", s.output.monoChannel);
    p.setValue("inputOffsetSamples", static_cast<juce::int64>(s.calibration.inputOffsetSamples)); p.setValue("outputOffsetSamples", static_cast<juce::int64>(s.calibration.outputOffsetSamples));
    p.setValue("calibrationDate", s.calibration.calibrationDate); p.setValue("calibrationIdentity", s.calibration.calibrationIdentity); p.setValue("calibrationAsioDeviceId", s.calibration.asioDeviceId);
    juce::Array<juce::var> calibrationInputs; for (const int input : s.calibration.physicalInputs) calibrationInputs.add(input);
    p.setValue("calibrationPhysicalInputs", juce::JSON::toString(calibrationInputs, true));
    juce::Array<juce::var> calibrationRight; for (const int input : s.calibration.physicalInputsRight) calibrationRight.add(input);
    p.setValue("calibrationPhysicalInputsRight", juce::JSON::toString(calibrationRight, true));
    juce::Array<juce::var> recent; for (const auto& path : s.recentProjects) recent.add(path);
    p.setValue("recentProjects", juce::JSON::toString(recent, true)); p.setValue("windowState", s.windowState);
    for (std::size_t i = 0; i < RecorderShortcuts::count; ++i)
        p.setValue(RecorderShortcuts::field(RecorderCommand(i)), s.shortcuts.keys[i]);
    p.setValue("shortcutRevision", 2); // 2 = the stop key defaults to spacebar; older files migrate F10 once
    return p.createXml("RECORDER_SETTINGS")->toString();
}
juce::Result decode(const juce::String& text, UserSettings& out)
{
    try
    {
    const auto xml = juce::parseXML(text);
    if (xml == nullptr || !xml->hasTagName("RECORDER_SETTINGS")) return juce::Result::fail(ko("설정 파일을 읽을 수 없습니다."));
    juce::PropertySet p; p.restoreFromXml(*xml);
    const auto number = [&](const juce::String& name, Sample fallback)
    {
        const auto value = p.getValue(name, juce::String(static_cast<juce::int64>(fallback))).toStdString(); Sample parsed = 0;
        const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) throw std::invalid_argument("설정의 정수 값이 잘못되었습니다.");
        return parsed;
    };
    const auto bounded = [&](const juce::String& name, Sample fallback, Sample lower, Sample upper)
    { const auto n = number(name, fallback); if (n < lower || n > upper) throw std::invalid_argument("설정 값의 범위를 벗어났습니다."); return n; };
    const auto integer = [&](const juce::String& name, int fallback)
    { return static_cast<int>(bounded(name, fallback, (std::numeric_limits<int>::min)(), (std::numeric_limits<int>::max)())); };
    const auto boolean = [&](const juce::String& name, bool fallback) { return bounded(name, fallback ? 1 : 0, 0, 1) != 0; };
    if (integer("schemaVersion", 0) != 1 || p.getValue("productId") != ProductIdentity::internalId()) return juce::Result::fail(ko("지원하지 않는 설정 파일입니다."));
    UserSettings s; s.asioDeviceId = p.getValue("asioDeviceId"); s.bufferSize = integer("bufferSize", 256);
    s.audioDefaultsApplied = boolean("audioDefaultsApplied", false);
    s.preferredSampleRate = static_cast<std::uint32_t>(bounded("preferredSampleRate", 48000, 1, (std::numeric_limits<std::uint32_t>::max)()));
    for (size_t i = 0; i < 2; ++i)
    {
        s.cameraEnabled[i] = boolean(key("cameraEnabled", i), i == 0); s.cameraDeviceIds[i] = p.getValue(key("cameraDeviceId", i)); s.cameraModes[i] = p.getValue(key("cameraMode", i));
        s.calibration.cameraDeviceIds[i] = p.getValue(key("calibrationCameraDeviceId", i)); s.calibration.cameraModes[i] = p.getValue(key("calibrationCameraMode", i));
        s.calibration.cameraOffsetSamples[i] = number(key("cameraOffsetSamples", i), 0);
        s.cameraRotation[i] = static_cast<int>(bounded(key("cameraRotation", i), 0, 0, 270));
    }
    const auto inputs = juce::JSON::parse(p.getValue("physicalInputs", "[]"));
    for (size_t i = 0; i < 8; ++i)
    { s.microphoneNames[i] = p.getValue(key("microphoneName", i)); s.microphoneArmed[i] = boolean(key("microphoneArmed", i), true); s.stereoSlots[i] = boolean(key("stereoSlot", i), false); }
    const auto calibrationInputs = juce::JSON::parse(p.getValue("calibrationPhysicalInputs", "[]"));
    const auto calibrationRight = juce::JSON::parse(p.getValue("calibrationPhysicalInputsRight", "[]"));
    const auto recent = juce::JSON::parse(p.getValue("recentProjects", "[]"));
    if (!inputs.isArray() || !calibrationInputs.isArray() || !recent.isArray()) return juce::Result::fail(ko("설정의 입력 또는 최근 프로젝트 목록이 잘못되었습니다."));
    for (const auto& input : *inputs.getArray()) { if (!input.isInt()) return juce::Result::fail(ko("물리 입력 번호가 잘못되었습니다.")); s.physicalInputs.push_back(static_cast<int>(input)); }
    for (const auto& input : *calibrationInputs.getArray()) { if (!input.isInt()) return juce::Result::fail(ko("보정 입력 번호가 잘못되었습니다.")); s.calibration.physicalInputs.push_back(static_cast<int>(input)); }
    if (!calibrationRight.isArray()) return juce::Result::fail(juce::String::fromUTF8("보정용 오른쪽 입력 목록이 올바르지 않습니다."));
    for (const auto& input : *calibrationRight.getArray())
    {
        if (!input.isInt() || int(input) < -1 || int(input) > 255) return juce::Result::fail(juce::String::fromUTF8("보정용 오른쪽 입력이 올바르지 않습니다."));
        s.calibration.physicalInputsRight.push_back(int(input));
    }
    for (const auto& path : *recent.getArray()) { if (!path.isString()) return juce::Result::fail(ko("최근 프로젝트 경로가 잘못되었습니다.")); s.recentProjects.add(path.toString()); }
    s.output.mono = boolean("outputMono", false); s.output.left = integer("outputLeft", -1); s.output.right = integer("outputRight", -1); s.output.monoChannel = integer("outputMonoChannel", -1);
    s.calibration.inputOffsetSamples = number("inputOffsetSamples", 0); s.calibration.outputOffsetSamples = number("outputOffsetSamples", 0);
    s.calibration.calibrationDate = p.getValue("calibrationDate"); s.calibration.calibrationIdentity = p.getValue("calibrationIdentity"); s.calibration.asioDeviceId = p.getValue("calibrationAsioDeviceId");
    for (std::size_t i = 0; i < RecorderShortcuts::count; ++i)
        s.shortcuts.keys[i] = p.getValue(RecorderShortcuts::field(RecorderCommand(i)), s.shortcuts.keys[i]);
    // One-time migration of the 0.1.5 defaults (stop = F10). A file written by 0.1.6+ carries shortcutRevision 2, so a
    // stop key the user deliberately set back to F10 is kept.
    if (integer("shortcutRevision", 1) < 2 && s.shortcuts[RecorderCommand::recordStop] == "F10" && s.shortcuts[RecorderCommand::playStop] == "spacebar")
        s.shortcuts.keys[std::size_t(RecorderCommand::recordStop)] = "spacebar";
    // 0.1.12 adds the save shortcut. A file written before it has no field for it: every other binding stays as the user set
    // it, and save takes the first free candidate. Six distinct candidates against five other commands guarantee a free one,
    // so a valid old file always loads; a duplicate among the other keys still fails validate() as before.
    if (!p.containsKey(RecorderShortcuts::field(RecorderCommand::saveProject)))
    {
        static_assert(RecorderShortcuts::count - 1 < 6, "keep more save-key candidates than other commands");
        for (const auto* candidate : {"ctrl + S", "ctrl + shift + S", "ctrl + alt + S", "ctrl + shift + alt + S", "F12", "ctrl + F12"})
        { s.shortcuts.keys[std::size_t(RecorderCommand::saveProject)] = candidate; if (s.shortcuts.validate().wasOk()) break; }
    }
    s.windowState = p.getValue("windowState"); const auto valid = s.validate(); if (valid.wasOk()) out = std::move(s); return valid;
    }
    catch (const std::exception& e) { return juce::Result::fail(juce::String::fromUTF8(e.what())); }
}
}
juce::Result OutputMapping::validate() const
{
    if (left < -1 || right < -1 || monoChannel < -1) return juce::Result::fail(ko("재생 출력 채널 번호가 잘못되었습니다."));
    if (!mono && ((left == -1) != (right == -1) || (left >= 0 && left == right))) return juce::Result::fail(ko("재생 출력 왼쪽과 오른쪽은 서로 다른 채널을 선택하세요."));
    return juce::Result::ok();
}
juce::String RecorderShortcuts::name(RecorderCommand c)
{
    const char* names[] {"녹화 시작", "녹화 정지", "재생 / 정지", "스플릿", "마커 추가", "프로젝트 저장"};
    return ko(names[std::size_t(c)]);
}
const char* RecorderShortcuts::field(RecorderCommand c)
{
    const char* fields[] {"shortcutRecordStart", "shortcutRecordStop", "shortcutPlayStop", "shortcutSplit", "shortcutMarker", "shortcutSaveProject"};
    return fields[std::size_t(c)];
}
juce::Result RecorderShortcuts::validate() const
{
    for (std::size_t i = 0; i < count; ++i)
    {
        auto value = keys[i].trim().toLowerCase();
        if (value.isEmpty() || value.length() > 64) return juce::Result::fail(name(RecorderCommand(i)) + ko(" 키를 지정하세요."));
        auto base = value;
        for (const auto* modifier : {"ctrl + ", "shift + ", "alt + "}) if (base.startsWith(modifier)) base = base.substring(int(std::strlen(modifier)));
        const bool functionKey = base == "f" + juce::String(base.substring(1).getIntValue()) && base.substring(1).getIntValue() >= 1 && base.substring(1).getIntValue() <= 35;
        const bool named = juce::StringArray{"spacebar", "return", "escape", "backspace", "delete", "tab", "insert", "home", "end", "page up", "page down", "cursor left", "cursor right", "cursor up", "cursor down", "play", "stop", "fast forward", "rewind"}.contains(base);
        const bool printable = base.length() == 1 && base[0] >= 33 && base[0] <= 126;
        const bool extended = base.startsWith("numpad ") && juce::StringArray{"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "+", "-", "*", "/", ".", "=", "separator", "delete"}.contains(base.substring(7));
        if (!functionKey && !named && !printable && !extended) return juce::Result::fail(ko("키 입력 버튼으로 단축키를 지정하세요."));
        if (base == "escape" || base == "tab" || base == "return" || value == "delete" || value == "ctrl + z" || value == "ctrl + shift + z" || value == "alt + f4")
            return juce::Result::fail(ko("취소·탐색·편집에 사용 중인 키입니다: ") + keys[i]);
        for (std::size_t j = 0; j < i; ++j)
            if (value.removeCharacters(" ") == keys[j].trim().toLowerCase().removeCharacters(" ")
                && !(RecorderCommand(j) == RecorderCommand::recordStop && RecorderCommand(i) == RecorderCommand::playStop))
                return juce::Result::fail(ko("다른 동작과 단축키가 겹칩니다: ") + keys[i]);
    }
    return juce::Result::ok();
}
juce::Result UserSettings::validate(int deviceInputCount) const
{
    const auto shortcutResult = shortcuts.validate(); if (shortcutResult.failed()) return shortcutResult;
    const auto mapping = output.validate(); if (mapping.failed()) return mapping;
    if (bufferSize <= 0 || preferredSampleRate == 0 || physicalInputs.size() > 8) return juce::Result::fail(ko("오디오 장치 설정이 잘못되었습니다."));
    if (deviceInputCount < 0 || deviceInputCount > 256) return juce::Result::fail(ko("오디오 장치 입력 수가 잘못되었습니다."));
    std::set<int> seen;
    for (size_t i = 0; i < stereoSlots.size(); ++i)
    {
        const int left = i < physicalInputs.size() ? physicalInputs[i] : -1;
        if (left < -1 || left >= deviceInputCount || (stereoSlots[i] && (left < 0 || left + 1 >= deviceInputCount)))
            return juce::Result::fail(ko("선택한 모노 또는 스테레오 물리 입력이 없습니다."));
        if (left >= 0 && (!seen.insert(left).second || (stereoSlots[i] && !seen.insert(left + 1).second)))
            return juce::Result::fail(ko("물리 입력이 다른 마이크 슬롯과 중복됩니다."));
    }
    if (cameraEnabled[0] && cameraEnabled[1] && cameraDeviceIds[0].isNotEmpty() && cameraDeviceIds[0] == cameraDeviceIds[1]) return juce::Result::fail(ko("같은 카메라를 두 번 선택할 수 없습니다."));
    for (const int rotation : cameraRotation) if (rotation != 0 && rotation != 90 && rotation != 180 && rotation != 270) return juce::Result::fail(ko("카메라 회전 값이 잘못되었습니다."));
    for (const auto& path : recentProjects) if (!juce::File::isAbsolutePath(path)) return juce::Result::fail(ko("최근 프로젝트 위치가 잘못되었습니다."));
    return juce::Result::ok();
}
RecorderSettings::RecorderSettings(const juce::File& testRoot)
    : settingsFile(ProductIdentity::settingsDirectory(testRoot).getChildFile(ProductIdentity::settingsFileName())), worker([this] { run(); }) {}
RecorderSettings::~RecorderSettings()
{
    { const std::lock_guard<std::mutex> lock(mutex); stopping = true; }
    wake.notify_one(); worker.join();
}
juce::Result RecorderSettings::load()
{ return settingsFile.existsAsFile() ? decode(settingsFile.loadFileAsString(), state) : settingsFile.exists() ? juce::Result::fail(ko("설정 경로가 파일이 아닙니다.")) : juce::Result::ok(); }
juce::Result RecorderSettings::set(UserSettings next)
{ const auto valid = next.validate(); if (valid.wasOk()) state = std::move(next); return valid; }
void RecorderSettings::rememberProject(const juce::File& file)
{
    state.recentProjects.removeString(file.getFullPathName()); state.recentProjects.insert(0, file.getFullPathName());
    while (state.recentProjects.size() > 20) state.recentProjects.remove(state.recentProjects.size() - 1);
}
std::future<juce::Result> RecorderSettings::save()
{
    Request request; auto future = request.completion.get_future(); const auto valid = state.validate();
    if (valid.failed()) { request.completion.set_value(valid); return future; }
    request.xml = encode(state);
    { const std::lock_guard<std::mutex> lock(mutex); pending.push_back(std::move(request)); }
    wake.notify_one(); return future;
}
void RecorderSettings::run()
{
    for (;;)
    {
        Request request;
        {
            std::unique_lock<std::mutex> lock(mutex); wake.wait(lock, [&] { return stopping || !pending.empty(); });
            if (pending.empty() && stopping) return;
            request = std::move(pending.front()); pending.pop_front();
        }
        try { request.completion.set_value(writeRecorderTextVerified(settingsFile, request.xml, [](const auto& text) { UserSettings verified; return decode(text, verified); })); }
        catch (const std::exception& e) { request.completion.set_value(juce::Result::fail(juce::String::fromUTF8(e.what()))); }
    }
}
}
