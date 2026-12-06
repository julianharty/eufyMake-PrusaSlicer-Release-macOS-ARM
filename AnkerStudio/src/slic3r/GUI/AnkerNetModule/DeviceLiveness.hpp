#ifndef DEVICE_LIVENESS_HPP
#define DEVICE_LIVENESS_HPP

#include <cstdint>
#include <limits>

namespace AnkerNet {

// Decides whether a printer is reachable, from MQTT traffic alone.
//
// The device-list API has no online flag, and a printer says nothing when it is
// switched off, so the only evidence is silence. An idle printer can also be quiet for
// long stretches, so silence alone is not enough: after a while we ask it for its status
// (commandType 1027 on /query) and only call it offline once it has ignored at least
// `minUnansweredProbes` of those. Publishes are QoS 0 and can be lost, hence more than
// one. An offline printer keeps being asked, so it is noticed when it returns.
//
// Pure logic with the clock passed in, so it can be tested without a broker. All times
// are milliseconds on one monotonic clock. The caller owns the State, runs decide() on a
// timer while the broker connection is up, and performs the action it returns.
namespace liveness {

struct Timing {
    // A printer not heard from since we started watching it (app start, broker
    // reconnect, newly added): find out quickly whether it is there at all.
    int64_t firstProbeEveryMs = 5000;
    int64_t firstOfflineAfterMs = 15000;
    // A printer we have heard from: tolerate gaps before asking, and longer before
    // giving up, so a brief network wobble does not flip it offline.
    int64_t probeAfterMs = 20000;
    int64_t probeEveryMs = 10000;
    int64_t offlineAfterMs = 45000;
    // An offline printer: keep asking at this rate.
    int64_t offlineProbeEveryMs = 15000;
    // Never give up on a printer before this many probes went unanswered, nor before
    // the most recent one has had this long to be answered.
    int minUnansweredProbes = 2;
    int64_t answerWindowMs = 3000;
};

struct State {
    int64_t watchingSinceMs = 0; // when watching (re)started; silence is measured from here
    int64_t lastHeardMs = 0;     // last frame received from the printer; 0 = none since then
    int64_t lastProbeMs = 0;     // last status query actually published; 0 = none since then
    int unansweredProbes = 0;    // queries published since the printer was last heard
    bool online = true;          // optimistic until proven otherwise
};

enum class Action { None, Probe, MarkOffline };

// (Re)start watching: forget what was heard and asked, keep the current verdict.
inline void onWatchStart(State& s, int64_t nowMs)
{
    s.watchingSinceMs = nowMs;
    s.lastHeardMs = 0;
    s.lastProbeMs = 0;
    s.unansweredProbes = 0;
}

// A frame arrived from the printer. Returns true if this brings it back online.
inline bool onHeard(State& s, int64_t nowMs)
{
    const bool wasOffline = !s.online;
    s.lastHeardMs = nowMs;
    s.unansweredProbes = 0;
    s.online = true;
    return wasOffline;
}

// A status query was published to the printer.
inline void onProbeSent(State& s, int64_t nowMs)
{
    s.lastProbeMs = nowMs;
    ++s.unansweredProbes;
}

inline Action decide(const State& s, int64_t nowMs, const Timing& t = Timing())
{
    const bool heard = s.lastHeardMs != 0 && s.lastHeardMs >= s.watchingSinceMs;
    const int64_t silentFor = nowMs - (heard ? s.lastHeardMs : s.watchingSinceMs);
    const int64_t sinceProbe = s.lastProbeMs == 0
        ? (std::numeric_limits<int64_t>::max)() : nowMs - s.lastProbeMs;

    if (!s.online)
        return sinceProbe >= t.offlineProbeEveryMs ? Action::Probe : Action::None;

    const int64_t offlineAfter = heard ? t.offlineAfterMs : t.firstOfflineAfterMs;
    if (silentFor >= offlineAfter && s.unansweredProbes >= t.minUnansweredProbes &&
        sinceProbe >= t.answerWindowMs)
        return Action::MarkOffline;

    if (heard)
        return (silentFor >= t.probeAfterMs && sinceProbe >= t.probeEveryMs)
            ? Action::Probe : Action::None;
    return sinceProbe >= t.firstProbeEveryMs ? Action::Probe : Action::None;
}

} // namespace liveness
} // namespace AnkerNet

#endif // DEVICE_LIVENESS_HPP
