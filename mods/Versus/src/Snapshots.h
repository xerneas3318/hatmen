#pragma once

// Timestamped snapshots of a remote character, played back slightly in the past so motion is
// smooth regardless of network jitter.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>

#include "Pose.h"

namespace versus {

struct Snapshot {
    double time = 0; // sender clock, seconds
    float matrix[16] {};
    bool hasPose = false;
    pose::Pose pose;
};

// Maps the sender's clock onto ours: the smallest (arrival - send) seen is the best estimate of
// the clock offset plus minimal latency; it creeps up slowly to follow drift.
class RemoteClock {
public:
    void Observe(double p_Sent, double p_Now) {
        const double d = p_Now - p_Sent;
        if (!m_Valid || std::fabs(d - m_Offset) > 2.0) m_Offset = d;
        else m_Offset = std::min(d, m_Offset + 0.00005);
        m_Valid = true;
    }
    double ToRemote(double p_Now) const { return p_Now - m_Offset; }
    bool Valid() const { return m_Valid; }
    void Reset() { m_Valid = false; }

private:
    double m_Offset = 0;
    bool m_Valid = false;
};

class SnapshotBuffer {
public:
    void Push(Snapshot&& p_Snap) {
        if (!m_Snaps.empty() && p_Snap.time <= m_Snaps.back()->time) {
            if (m_Snaps.back()->time - p_Snap.time < 1.0) return; // stale duplicate
            m_Snaps.clear();                                      // sender restarted
        }
        m_Snaps.push_back(std::make_unique<Snapshot>(std::move(p_Snap)));
        while (m_Snaps.size() > 12) m_Snaps.pop_front();
    }

    // Interpolated state at the given sender time (clamped to what we have).
    bool Sample(double p_Time, Snapshot& p_Out) {
        if (m_Snaps.empty()) return false;
        while (m_Snaps.size() > 2 && m_Snaps[1]->time <= p_Time) m_Snaps.pop_front();
        const Snapshot& a = *m_Snaps.front();
        if (m_Snaps.size() < 2 || p_Time <= a.time) { p_Out = a; return true; }
        const Snapshot& b = *m_Snaps[1];
        const float t = static_cast<float>(std::clamp((p_Time - a.time) / (b.time - a.time), 0.0, 1.0));
        const float dx = b.matrix[12] - a.matrix[12], dy = b.matrix[13] - a.matrix[13], dz = b.matrix[14] - a.matrix[14];
        if (dx * dx + dy * dy + dz * dz > 9.f) { p_Out = t < 0.5f ? a : b; return true; } // teleport: don't slide
        p_Out.time = p_Time;
        for (int i = 0; i < 16; ++i) p_Out.matrix[i] = a.matrix[i] + (b.matrix[i] - a.matrix[i]) * t;
        for (int r = 0; r < 3; ++r) { // re-normalise the blended axes
            float* v = p_Out.matrix + r * 4;
            const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (n < 0.1f) { std::memcpy(p_Out.matrix, b.matrix, 48); break; }
            for (int i = 0; i < 3; ++i) v[i] /= n;
        }
        p_Out.hasPose = a.hasPose && b.hasPose;
        if (p_Out.hasPose) pose::Blend(a.pose, b.pose, t, p_Out.pose);
        else if (b.hasPose || a.hasPose) { p_Out.pose = b.hasPose ? b.pose : a.pose; p_Out.hasPose = true; }
        return true;
    }

    double Latest() const { return m_Snaps.empty() ? -1e9 : m_Snaps.back()->time; }
    bool Empty() const { return m_Snaps.empty(); }
    void Clear() { m_Snaps.clear(); }

private:
    std::deque<std::unique_ptr<Snapshot>> m_Snaps;
};

} // namespace versus
