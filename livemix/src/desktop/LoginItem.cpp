#include "LoginItem.h"
#include "LiveMixSettings.h"
#include "Localisation.h"

namespace gocue::livemix
{
juce::String LoginItem::setEnabled (LiveMixSettings& settings, bool on)
{
    const auto here = location();
    if (on && here.temporary())
        return tr ("LiveMix를 응용 프로그램 폴더로 옮긴 뒤 다시 열어 주세요.");

    const auto before = status();
    const bool registered = before == Status::enabled || before == Status::needsApproval;
    auto error = registered == on ? juce::String() : changeRegistration (on);
    const auto after = status();
    if (on && (after == Status::enabled || after == Status::needsApproval))
    {
        settings.setLoginItemPath (here.bundle);
        if (after == Status::needsApproval)
            return tr ("시스템 설정의 로그인 항목에서 LiveMix를 허용해 주세요.");
        return {};
    }
    if (! on && (after == Status::off || after == Status::notFound))
    {
        settings.setLoginItemPath ({});
        return {};
    }
    if (error.isEmpty())
        return tr ("로그인 항목을 변경하지 못했습니다.");
    return trf ("로그인 항목을 변경하지 못했습니다: {0}", error);
}

juce::String LoginItem::refreshAfterMove (LiveMixSettings& settings)
{
    const auto previous = settings.getLoginItemPath();
    if (previous.isEmpty())
        return {};

    const auto here = location();
    if (here.temporary() || here.bundle == previous)
        return {};

    // A revoked approval must be respected, even if the bundle moved.
    if (status() == Status::needsApproval)
        return tr ("시스템 설정의 로그인 항목에서 LiveMix를 허용해 주세요.");

    if (enabled())
    {
        if (const auto error = changeRegistration (false); error.isNotEmpty())
            return trf ("로그인 항목을 변경하지 못했습니다: {0}", error);
    }
    return setEnabled (settings, true);
}
}
