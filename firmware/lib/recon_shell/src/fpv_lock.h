#pragma once
// The receiver reports a cumulative byte counter, including zero at boot.
struct FpvLockCounter {
    int previous = -1;
    bool update(int value) {
        const bool advance = previous >= 0 && value == ((previous + 1) & 255);
        previous = value;
        return advance;
    }
};

// Rows are also sent for unsynchronised snow and the raw Hop preview.
static inline bool fpv_synced(bool video, bool scanning, unsigned rows, unsigned error) {
    return video && !scanning && rows && !error;
}
