/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description: Common helpers
 * ----------------------------------------------------------------------------
 * This file is part of 'pvSave'. It is subject to the license terms in the
 * LICENSE.txt file found in the top-level directory of this distribution,
 * and at:
 *    https://confluence.slac.stanford.edu/display/ppareg/LICENSE.html.
 * No part of 'pvSave', including this file, may be copied, modified,
 * propagated, or distributed except according to the terms contained in the
 * LICENSE.txt file.
 * ----------------------------------------------------------------------------
 **/

#pragma once

#include <dbAccess.h>
#include <stdint.h>
#include <errlog.h>

namespace pvsave
{
    
enum ELoggingLevel
{
    LL_ExtraTrace = -3,
    LL_Trace = -2,
    LL_Debug = -1,
    LL_Info = 0,
    LL_Warn,
    LL_Err,
};

/**
 * Save NOW! Locks the save mutex
 */
void saveAllNow();

/**
 * Returns IOSCANPVT instance used by all status records
 */
IOSCANPVT* statusIoScan();

/**
 * Returns the last proc time for the specified monitor set
 * if -1, returns last proc time for any monitor set
 */
epicsTimeStamp lastProcTime(int ms = -1);

/**
 * Returns the last processing duration for the monitor set.
 * Returns 0 on error.
 */
uint32_t lastProcDuration(int ms);

/**
 * Returns the last status for the specified monitor set
 * if -1, returns last proc time for any monitor set
 */
int lastStatus(int ms = -1);

/**
 * Current logging level
 */
extern ELoggingLevel logLevel;

/**
 * Current save thread priority (unchanged after iocInit)
 */
extern int configuredThreadPriority;

} // namespace pvsave

/**
 * Logging macros.
 */
#define LOG_MSG(_level, ...) \
    do { \
        if (_level >= pvsave::logLevel) \
            errlogPrintf(__VA_ARGS__); \
    } while (0)

#define LOG_TRACE2(...) LOG_MSG(LL_ExtraTrace, __VA_ARGS__)
#define LOG_TRACE(...) LOG_MSG(LL_Trace, __VA_ARGS__)
#define LOG_WARN(...) LOG_MSG(LL_Warn, __VA_ARGS__)
#define LOG_ERR(...) LOG_MSG(LL_Err, __VA_ARGS__)
#define LOG_DBG(...) LOG_MSG(LL_Debug, __VA_ARGS__)
#define LOG_INFO(...) LOG_MSG(LL_Info, __VA_ARGS__)

/**
 * Simple RAII locker for DB scan locks.
 */
class dbAutoScanLock
{
    dbCommon* pdb_;

public:
    dbAutoScanLock(dbCommon* pdb) :
        pdb_(pdb)
    {
        if (pdb)
            dbScanLock(pdb);
    }

    ~dbAutoScanLock()
    {
        if (pdb_)
            dbScanUnlock(pdb_);
    }
};

/**
 * \brief Wraps a guarded resource to enforce locked accesses.
 */
template<typename T>
class lockedResource final {
public:
    template<typename...A>
    lockedResource(A&&...args) :
        r_(args...)
    {
    }

    ~lockedResource() = default;

    struct resource final {
        resource() = delete;

        resource(T& r, epicsMutex& mutex) :
            r_(r),
            mutex_(&mutex)
        {
            mutex_->lock();
        }

        resource(const resource& r) = delete;

        resource(resource&& r) {
            r.mutex_->lock(); // We'll recrusively release this, too.
            r_ = r.r_;
            mutex_ = r.mutex_;
        }

        ~resource() {
            if (mutex_)
                mutex_->unlock();
        }

        /* Release the lock on the resource (makes dtor a no-op) */
        void release() {
            if (mutex_)
                mutex_->unlock();
            mutex_ = nullptr;
        }

        inline T* operator->() { return &r_; }
        inline const T* operator->() const { return &r_; }

        inline T& operator*() { return r_; }
        inline const T& operator*() const { return r_; }
    private:
        T& r_;
        epicsMutex* mutex_;
    };

    /**
     * \brief Access resource via safe RAII wrapper.
     */
    resource access() {
        return resource(r_, mutex_);
    }

private:
    T r_;
    epicsMutex mutex_;
};

inline uint64_t makeAtomicTs(const epicsTimeStamp& ts) {
    return uint64_t(ts.secPastEpoch) << 32 | ts.nsec;
}

inline epicsTimeStamp decomposeAtomicTs(uint64_t t) {
    return {
        .secPastEpoch = uint32_t(t >> 32),
        .nsec = uint32_t(t & 0xFFFFFFFF),
    };
}
