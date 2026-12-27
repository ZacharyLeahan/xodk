// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// RECOVER on the XBOX LIVE tab, on plain values (profile_recovery.hpp).

#include "profile_recovery.hpp"

namespace dash::profile_recovery {

using profile_creation::Answer;

// --- The steps

Reply ClassifyReply(profile_creation::Outcome outcome, uint32_t serviceCode)
{
    using profile_creation::Outcome;
    switch (outcome) {
    case Outcome::SENT:
        return Reply::KEY_SENT;
    case Outcome::REGISTERED:
        return Reply::REGISTERED;
    case Outcome::RECOVERED:
        return Reply::RECOVERED;
    case Outcome::KEY_REFUSED:
        return Reply::WRONG_KEY;
    case Outcome::SERVICE_REFUSED:
        if (serviceCode == profile_creation::CODE_RECOVERY_KEY_WRONG)
            return Reply::WRONG_KEY;
        if (serviceCode == profile_creation::CODE_RECOVERY_KEY_EXPIRED)
            return Reply::KEY_EXPIRED;
        break;
    default:
        break;
    }
    return Reply::OTHER;
}

Step GetNextStep(Step step, Answer answer, Reply reply)
{
    switch (step) {
    case Step::ASK_KEY:
        return answer == Answer::ACCEPTED ? Step::RECOVER_PAGE : answer == Answer::DECLINED ? Step::SEND_PAGE : Step::DONE;
    case Step::SEND_PAGE:
        return answer == Answer::ACCEPTED ? Step::SENDING_KEY : Step::ASK_KEY;
    case Step::SENDING_KEY:
        return reply == Reply::KEY_SENT ? Step::RECOVER_PAGE : Step::SEND_PAGE;
    case Step::RECOVER_PAGE:
        return answer == Answer::ACCEPTED ? Step::REGISTERING : Step::ASK_KEY;
    case Step::REGISTERING:
        return reply == Reply::REGISTERED ? Step::RECOVERING : Step::RECOVER_PAGE;
    case Step::RECOVERING:
        return reply == Reply::RECOVERED ? Step::DONE : reply == Reply::KEY_EXPIRED ? Step::SEND_PAGE : Step::RECOVER_PAGE;
    case Step::DONE:
        break;
    }
    return Step::DONE;
}

profile_creation::Request GetStepRequest(Step step)
{
    using profile_creation::Request;
    return step == Step::SENDING_KEY ? Request::RECOVERY_KEY_REQUEST : step == Step::REGISTERING ? Request::RECOVERY_REGISTRATION : Request::RECOVERY;
}

// --- The pages

bool IsKeyAllowed(std::string_view text)
{
    return profile_creation::GetFieldProblem(profile_creation::FieldKind::RECOVERY_KEY, text).empty();
}

}  // namespace dash::profile_recovery
