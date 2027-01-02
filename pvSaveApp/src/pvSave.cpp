/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description: Core of pvSave and iocsh functions.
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

#include <memory>
#include <stdio.h>
#include <string>
#include <unordered_map>
#include <vector>
#include <atomic>

#include "common.h"
#include "pvsave/pvSave.h"

#include "dbScan.h"
#include "epicsAlgorithm.h"
#include "epicsExport.h"
#include "epicsStdio.h"
#include "epicsStdlib.h"
#include "epicsString.h"
#include "epicsThread.h"
#include "epicsTime.h"
#include "initHooks.h"
#include "iocsh.h"
#include "macLib.h"
#include "dbAccess.h"
#include "dbStaticLib.h"

using namespace pvsave;

constexpr int MAX_LINE_LENGTH = 1024;
constexpr int DEFAULT_THREAD_PRIO = epicsThreadPriorityCAServerLow;

int pvsave::configuredThreadPriority = DEFAULT_THREAD_PRIO;
static epicsThreadId s_threadId = 0;

static epicsTimeStamp s_lastProcTime;
static std::atomic_int s_lastStatus;

ELoggingLevel pvsave::logLevel = ELoggingLevel::LL_Info;

/** Global list of IO backend instances */
std::map<std::string, pvsave::SaveRestoreIO*>& pvsave::ioBackends()
{
    static std::map<std::string, pvsave::SaveRestoreIO*> b;
    return b;
}

pvsave::DataSource* pvsave::dataSource()
{
    static DataSource* s;
    if (!s) {
        s = createDataSourceDb();
    }
    return s;
}

/**
 * \brief Describes a set of PVs to be monitored and saved at a specific rate
 * A monitor set may have multiple IO backends associated with it
 */
struct MonitorSet {
    MonitorSet(const std::string& _name, double _period) :
        name(_name),
        period(_period),
        stage(-1)
    {
    }
    std::string name;
    double period;

    int stage;
    std::vector<pvsave::SaveRestoreIO*> io;
    std::vector<std::string> pvList;
    class SaveContext* context;
};

std::unordered_map<std::string, std::shared_ptr<MonitorSet>> monitorSets;

/**
 * \brief pvSave Context
 * Contexts are actual instantiations of monitor sets and contain runtime specific data
 * such as last processed time, connected channels, etc.
 */
class SaveContext
{
public:
    SaveContext(std::shared_ptr<MonitorSet> set) :
        monitorSet_(set)
    {
        monitorSet_->context = this;
    }

    void init();
    bool save();
    bool restore(pvsave::SaveRestoreIO* io);
    bool restore();

    // Returns the channels
    inline const std::vector<pvsave::DataSource::Channel>& channels() const
    {
        return channels_;
    }

    // Returns the monitor set we were configured with
    inline const std::shared_ptr<MonitorSet>& monitorSet() const
    {
        return monitorSet_;
    }

    static lockedResource<
        std::vector<SaveContext*>
    > saveContexts;

    /**
     * These fields are read by the status PVs, only atomic stores please!
     */
    std::atomic_uint64_t lastProc_;
    std::atomic_uint32_t lastProcDur_;
    std::atomic_int lastStatus_ = 0;

protected:
    std::shared_ptr<MonitorSet> monitorSet_;
    std::vector<pvsave::DataSource::Channel> channels_;
    bool pendingRestore_ = false;
};

lockedResource<std::vector<SaveContext*>> SaveContext::saveContexts;

//-------------------------------------------------------------------------//
// SaveContext Impl
//-------------------------------------------------------------------------//

/**
 * Called after device support init to connect/monitor all relevant PVs
 */
void SaveContext::init()
{
    pvsave::dataSource()->connect(monitorSet_->pvList, channels_);
}

/**
 * Save all data to all registered I/O backends
 */
bool SaveContext::save()
{
    lastStatus_ = 0;

    epicsTimeStamp start;
    epicsTimeGetCurrent(&start);

    std::vector<pvsave::Data> data;
    data.resize(channels_.size());
    for (size_t i = 0; i < channels_.size(); ++i) {
        pvsave::dataSource()->get(channels_[i], data[i]);
    }
    
    std::vector<pvsave::SaveRestoreIO*> ios;
    ios.reserve(16);
    
    // Begin read on each of our monitor sets
    for (auto& io : monitorSet_->io) {
        if (io->flags() & pvsave::SaveRestoreIO::Write) {
            if (!io->beginWrite()) {
                LOG_ERR("pvSave: io->beginWrite: save failed\n");
                lastStatus_ = 1;
                continue;
            }
            ios.push_back(io);
        }
    }
    
    // Read the data from each of the open channels
    for (size_t i = 0; i < channels_.size(); ++i) {
        pvsave::Data data;
        pvsave::dataSource()->get(channels_[i], data);

        // Forward the data to each of the IO backends
        for (auto& io : ios) {
            if (!io->writeData(channels_[i], data)) {
                LOG_ERR("pvSave: io->writeData: save failed\n");
                lastStatus_ = 1;
                // Fall-through to allow cleanup
            }
            LOG_TRACE2("pvSave: saved '%s'\n", channels_[i].channelName.c_str());
        }
    }
    
    // Finish off the write
    for (auto& io : ios) {
        if (!io->endWrite()) {
            lastStatus_ = 1;
            LOG_ERR("pvSave: io->endWrite: save failed\n");
        }
    }

    epicsTimeStamp end;
    epicsTimeGetCurrent(&end);

    auto diff = epicsTimeDiffInSeconds(&end, &start) * 1e3;
    if (diff >= double(UINT32_MAX))
        lastProcDur_ = 0xFFFFFFFF;
    else
        lastProcDur_ = uint32_t(diff);

    return true;
}

/**
 * Restore data from an I/O backend
 */
bool SaveContext::restore(pvsave::SaveRestoreIO* io)
{
    if (!(io->flags() & pvsave::SaveRestoreIO::Read))
        return false;

    LOG_INFO("Restoring from %s\n", monitorSet_->name.c_str());

    if (!io->beginRead()) {
        LOG_ERR("pvSave: io->beginRead: restore failed\n");
        return false;
    }

    std::map<std::string, pvsave::Data> pvs;
    if (!io->readData(pvs)) {
        LOG_ERR("pvSave: io->readData: restore failed\n");
        // Fallthrough to allow cleanup
    }

    if (!io->endRead()) {
        LOG_ERR("pvSave: io->endRead: restore failed\n");
    }

    for (size_t i = 0; i < channels_.size(); ++i) {
        auto it = pvs.find(channels_[i].channelName);
        if (it == pvs.end()) {
            continue; // PV not found in save data
        }
        pvsave::dataSource()->put(channels_[i], it->second);
    }

    return true;
}

/**
 * Restore data from all registered I/O backends
 */
bool SaveContext::restore()
{
    bool restoredAny = false;
    for (auto& io : monitorSet_->io) {
        if (restore(io)) {
            restoredAny = true;
            break;
        }
    }

    if (!restoredAny) {
        LOG_ERR("%s: restore failed: no backend was able to restore\n", "SaveContext::restore");
        return false;
    }
    return true;
}

//-------------------------------------------------------------------------//
// Utilities
//-------------------------------------------------------------------------//

epicsTimeStamp pvsave::lastProcTime(int ms)
{
    if (ms < 0) {
        return s_lastProcTime;
    }

    auto lr = SaveContext::saveContexts.access();
    if ((size_t)ms < lr->size()) {
        return decomposeAtomicTs((*lr)[ms]->lastProc_);
    } else {
        return {};
    }
}

uint32_t pvsave::lastProcDuration(int ms)
{
    auto lr = SaveContext::saveContexts.access();
    if ((size_t)ms < lr->size()) {
        return (*lr)[ms]->lastProcDur_;
    } else {
        return 0;
    }
}

int pvsave::lastStatus(int ms)
{
    if (ms < 0) {
        return s_lastStatus;
    }

    auto lr = SaveContext::saveContexts.access();
    if ((size_t)ms < lr->size()) {
        return (*lr)[ms]->lastStatus_;
    } else {
        return 0;
    }
}

void pvsave::saveAllNow()
{
    auto lr = SaveContext::saveContexts.access();

    epicsTimeStamp now;
    epicsTimeGetCurrent(&now);

    s_lastStatus = 0;
    for (auto& context : *lr) {
        if (!context->save()) {
            s_lastStatus = 1;
            LOG_ERR("Unable to save!\n");
        }
        context->lastProc_ = makeAtomicTs(now);
    }
    lr.release();

    // Kick off I/O scan for status records
    scanIoRequest(*statusIoScan());
}


//-------------------------------------------------------------------------//
// Utilities
//-------------------------------------------------------------------------//

static bool readPvList(FILE* fp, const char* defs, std::vector<std::string>& list)
{
    MAC_HANDLE* handle = nullptr;
    if (macCreateHandle(&handle, nullptr) != 0) {
        LOG_ERR("addSaveListPvsFromFile: macCreateHandle failed\n");
        return false;
    }

    char** pairs = nullptr;
    if (macParseDefns(handle, defs, &pairs) < 0) {
        LOG_ERR("addSaveListPvsFromFile: macParseDefns failed to parse definitions string\n");
        macDeleteHandle(handle);
        return false;
    }

    for (char** p = pairs; *p; p += 2)
        macPutValue(handle, *p, *(p + 1));

    char* result = NULL;
    for (;;) {
        char buf[MAX_LINE_LENGTH];
        char* line = buf;

        result = fgets(buf, sizeof(buf), fp);
        if (result == NULL)
            break;

        // Find start of comment and NULL terminate there
        char* s = nullptr;
        if ((s = strpbrk(line, "#")))
            *s = 0;

        char expanded[MAX_LINE_LENGTH] = {0};
        long elen = 0;
        if ((elen = macExpandString(handle, line, expanded, sizeof(expanded))) < 0) {
            LOG_WARN("addSaveListPvsFromFile: unexpanded macro string '%s'\n", expanded);
            // Treat this as a success
        }

        // Skip leading whitespace
        char* l = expanded;
        while (isspace(*l))
            l++;

        // ..and trim off trailing
        for (char* p = expanded + elen - 1; *p && p >= expanded; p--) {
            if (isspace(*p))
                *p = 0;
        }

        // Only insert if there's something left
        if (*l) {
            list.push_back(l);
            LOG_TRACE("addSaveListPvsFromFile: adding '%s'\n", l);
        }
    }

    macDeleteHandle(handle);
    free(pairs);
    return true;
}

static bool readPvListFile(const char* file, const char* defs, std::vector<std::string>& list)
{
    FILE* fp = fopen(file, "rb");
    if (!fp) {
        printf("readPvListFile: Unable to open %s\n", file);
        return false;
    }

    bool b = readPvList(fp, defs, list);

    fclose(fp);
    return b;
}

static std::shared_ptr<MonitorSet> findMonitorSet(const char* name)
{
    auto it = monitorSets.find(name);
    if (it == monitorSets.end())
        return {};
    return it->second;
}

static void tokenizeAndAdd(const char* recName, const char* fields, std::vector<std::string>& list)
{
    if (!fields) return;

    char buf[MAX_STRING_SIZE+1] = {0};
    int n = 0;
    for (const char* p = fields; *p; p++) {
        if (!isspace(*p)) {
            if (n > MAX_STRING_SIZE) {
                LOG_ERR("createSaveListFromDb: field too long: '%s'\n", buf);
                return;
            }
            buf[n++] = *p;
        } else if (n > 0) {
            buf[n] = 0;
            list.push_back(std::string(recName) + '.' + buf);
            LOG_TRACE("createSaveListFromDb: Adding '%s'\n", list[list.size()-1].c_str());
            n = 0;
        }
    }

    // Add any remaining
    if (n > 0) {
        buf[n] = 0;
        list.push_back(std::string(recName) + '.' + buf);
        LOG_TRACE("createSaveListFromDb: Adding '%s'\n", list[list.size()-1].c_str());
    }
}

//-------------------------------------------------------------------------//
// Thread proc
//-------------------------------------------------------------------------//

static void pvSaveThreadProc(void* data)
{
    epicsTimeStamp startTime;
    epicsTimeGetCurrent(&startTime);

    auto lr = SaveContext::saveContexts.access();

    double sleepTime = 30.f;
    for (auto& context : *lr)
        sleepTime = epicsMin(context->monitorSet()->period, sleepTime);
    lr.release();

    while (1) {
        epicsThreadSleep(sleepTime);
        sleepTime = 30.f;

        auto lr = SaveContext::saveContexts.access();

        epicsTimeStamp now;
        epicsTimeGetCurrent(&now);

        s_lastStatus = 0;
        for (auto& context : *lr) {
            double diff;
            epicsTimeStamp lastTs = decomposeAtomicTs(context->lastProc_);
            if ((diff = epicsTimeDiffInSeconds(&now, &lastTs)) < context->monitorSet()->period) {
                // Compute how long we should sleep for next iteration. This isn't going to be perfect though
                sleepTime = epicsMin(diff, sleepTime);
                continue;
            }

            if (!context->save()) {
                LOG_ERR("pvSave: save failed\n");
                s_lastStatus = 1;
            }
            context->lastProc_ = makeAtomicTs(now);
            sleepTime = epicsMin(sleepTime, context->monitorSet()->period);
        }

        lr.release();

        // Kick off I/O scan for status records
        scanIoRequest(*statusIoScan());
    }
}

void pvsInitHook(initHookState state)
{
    auto list = SaveContext::saveContexts.access();

    // Create the contexts and init everything else
    if (state == initHookAtIocBuild) {
        for (auto& ms : monitorSets) {
            list->push_back(new SaveContext(ms.second));
        }
    }
    // Kick off discovery of PVs
    else if (state == initHookAfterInitDevSup) {
        LOG_INFO("pvSave: Discovering PVs\n");
        for (auto& context : *list)
            context->init();

        // Pass 0 restore
        for (auto& context : *list) {
            if (context->monitorSet()->stage == state)
                context->restore();
        }
    } else if (state == initHookAfterInitDatabase) {
        // Pass 1 restore
        for (auto& context : *list) {
            if (context->monitorSet()->stage == state)
                context->restore();
        }
    } else if (state == initHookAfterIocRunning) {
        // Pass 2 restore
        for (auto& context : *list) {
            if (context->monitorSet()->stage == state)
                context->restore();
        }
        list.release(); //

        epicsThreadOpts opts;
        opts.joinable = false;
        opts.priority = configuredThreadPriority;
        opts.stackSize = epicsThreadStackMedium;
        s_threadId = epicsThreadCreateOpt("pvSave", pvSaveThreadProc, nullptr, &opts);

        if (!s_threadId) {
            errlogPrintf("pvSave thread failed to start\n");
            abort();
        }
    }
}

//-------------------------------------------------------------------------//
// IOCSH functions + registration
//-------------------------------------------------------------------------//

static void createSaveListCallFunc(const iocshArgBuf* buf)
{
    const char* name = buf[0].sval;
    double rate = buf[1].dval;

    if (rate < 10.0) {
        printf("createSaveList: rate must be >= 10 (%f)\n", rate);
        iocshSetError(-1);
        return;
    }

    if (!name) {
        printf("createSaveList expects 'name' parameter\n");
        iocshSetError(-1);
        return;
    }

    monitorSets.insert({name, std::make_shared<MonitorSet>(name, rate)});
}

static void addSaveListIOCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "addSaveListIO";
    const char* name = buf[0].sval;
    const char* ioName = buf[1].sval;

    if (!name || !ioName) {
        printf("%s: expected 'name' and 'ioName' parameter\n", funcName);
        iocshSetError(-1);
        return;
    }

    auto ms = findMonitorSet(name);
    if (!ms) {
        printf("%s: invalid monitor set name '%s'\n", funcName, name);
        iocshSetError(-1);
        return;
    }

    auto it = pvsave::ioBackends().find(ioName);
    if (it != pvsave::ioBackends().end()) {
        ms->io.push_back(it->second);
    } else {
        printf("%s: No such IO backend '%s'\n", funcName, ioName);
        iocshSetError(-1);
        return;
    }
}

static void addSaveListPvCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "addSaveListPv";
    const char* name = buf[0].sval;
    const char* pvPattern = buf[1].sval;

    if (!name || !pvPattern) {
        printf("%s: expected 'name' and 'pvPattern' parameter\n", funcName);
        iocshSetError(-1);
        return;
    }

    auto mset = findMonitorSet(name);
    if (!mset) {
        printf("%s: invalid monitor set name '%s'\n", funcName, name);
        iocshSetError(-1);
        return;
    }
    mset->pvList.push_back(pvPattern);
}

static void addSaveListPvsFromFileCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "addSaveListPvsFromFile";
    const char* name = buf[0].sval;
    const char* file = buf[1].sval;
    const char* macros = buf[2].sval;

    if (!name || !file || !macros) {
        printf("%s: expected 'name', 'file' and 'macros' parameter\n", funcName);
        iocshSetError(-1);
        return;
    }

    auto mset = findMonitorSet(name);
    if (!mset) {
        printf("%s: invalid monitor set name '%s'\n", funcName, name);
        iocshSetError(-1);
        return;
    }

    if (!readPvListFile(file, macros, mset->pvList)) {
        printf("%s: Unable to read '%s'\n", funcName, file);
        iocshSetError(-1);
    }
}

static void setSaveListRestoreStageCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "setSaveListRestoreStage";
    const char* name = buf[0].sval;
    const char* stage = buf[1].sval;

    if (!name || !stage) {
        printf("%s: expected 'name' and 'stage' parameter\n", funcName);
        iocshSetError(-1);
        return;
    }

    auto mset = findMonitorSet(name);
    if (!mset) {
        printf("%s: invalid monitor set name '%s'\n", funcName, name);
        iocshSetError(-1);
        return;
    }

    // Stage may be specified in an autosave-like way
    epicsUInt32 st;
    if (epicsParseUInt32(stage, &st, 10, NULL) == 0) {
        switch (st) {
        case 0:
            mset->stage = initHookAfterInitDevSup;
            break;
        case 1:
            mset->stage = initHookAfterInitDatabase;
            break;
        case 2:
            mset->stage = initHookAfterIocRunning;
            break;
        default:
            printf("%s: invalid stage '%d': 0, 1 or 2 allowed\n", funcName, st);
            iocshSetError(-1);
            return;
        }
    }
    // May also be a string
    else {
        if (!epicsStrCaseCmp(stage, "AfterInitDevSup")) {
            mset->stage = initHookAfterInitDevSup;
        } else if (!epicsStrCaseCmp(stage, "AfterInitDatabase")) {
            mset->stage = initHookAfterInitDatabase;
        } else if (!epicsStrCaseCmp(stage, "AfterIocRunning")) {
            mset->stage = initHookAfterIocRunning;
        } else {
            printf("%s: invalid stage '%s': 'AfterInitDevSup' (0), 'AfterInitDatabase' (1),"
                   "'AfterIocRunning' (2) allowed\n", funcName, stage);
            iocshSetError(-1);
        }
    }
}

static void pvSave_ShowSaveListsCallFunc(const iocshArgBuf* buf)
{
    for (auto& pair : monitorSets) {
        auto* context = pair.second->context;

        char timeStr[128];
        auto ts = decomposeAtomicTs(context->lastProc_);
        epicsTimeToStrftime(timeStr, sizeof(timeStr), "%c", &ts);

        printf("%s: %lu PVs\n", pair.first.c_str(), pair.second->pvList.size());
        printf("  Last Saved: %s\n", timeStr);
        printf("  Last Status: %d\n", context->lastStatus_.load());
        printf("  Last Save Duration: %d ms\n", context->lastProcDur_.load());
        printf("  IO ports:\n");
        for (size_t i = 0; i < pair.second->io.size(); ++i) {
            printf("   %zu:\n", i);
            pair.second->io[i]->report(stdout, 5);
        }
    }
}

static void pvSave_ShowChannelsCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "pvSave_ShowChannels";
    const char* name = buf[0].sval;
    const char* filter = buf[1].sval;

    if (!name) {
        printf("%s: expected 'name' parameter\n", funcName);
        iocshSetError(-1);
        return;
    }

    auto mset = findMonitorSet(name);
    if (!mset) {
        printf("%s: invalid monitor set name '%s'\n", funcName, name);
        iocshSetError(-1);
        return;
    }

    if (mset->context) {
        printf("%s (%lu channels)\n", name, mset->context->channels().size());
        for (auto &conn : mset->context->channels()) {
            // TODO: Better searching; use regexp or glob!
            if (filter && !strstr(conn.channelName.c_str(), filter))
                continue;
            printf("  %s\n", conn.channelName.c_str());
        }
    } else {
        printf("No channels yet\n");
    }
}

static void pvSave_SetThreadPrioCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "pvSave_SetThreadPrio";
    const char* prio = buf[0].sval;

    if (s_threadId) {
        printf("%s: thread is already created; this function must be called before iocInit!\n", funcName);
        iocshSetError(-1);
        return;
    }

    if (!strcmp(prio, "low")) {
        configuredThreadPriority = epicsThreadPriorityCAServerLow;
    } else if (!strncmp(prio, "med", 3)) {
        configuredThreadPriority = epicsThreadPriorityMedium;
    } else if (!strcmp(prio, "high")) {
        configuredThreadPriority = epicsThreadPriorityHigh;
    } else if (!strcmp(prio, "max")) {
        configuredThreadPriority = epicsThreadPriorityMax;
    } else if (!strcmp(prio, "min")) {
        configuredThreadPriority = epicsThreadPriorityMin;
    } else if (!strcmp(prio, "default")) {
        configuredThreadPriority = DEFAULT_THREAD_PRIO;
    } else {
        printf("%s: Unknown thread priority '%s': must be low, med, high, max, min or default\n",
               funcName, prio);
        iocshSetError(-1);
        return;
    }
}

static void pvSave_SaveCallFunc(const iocshArgBuf* buf)
{
    LOG_INFO("pvSave: Forcing save...\n");
    pvsave::saveAllNow();
}

static void pvSave_SetLogLevelCallFunc(const iocshArgBuf* buf)
{
    const char* funcName = "pvSave_SetLogLevel";
    if (!buf[0].sval) {
        printf("USAGE: pvSave_SetLogLevel [trace|debug|info|warn|err]\n");
        iocshSetError(-1);
        return;
    }
    
    if (!strcmp(buf[0].sval, "trace")) {
        logLevel = LL_Trace;
    } else if (!strcmp(buf[0].sval, "trace2")) {
        logLevel = LL_ExtraTrace;
    } else if (!strcmp(buf[0].sval, "debug")) {
        logLevel = LL_Debug;
    } else if (!strcmp(buf[0].sval, "info")) {
        logLevel = LL_Info;
    } else if (!strcmp(buf[0].sval, "warn")) {
        logLevel = LL_Warn;
    } else if (!strcmp(buf[0].sval, "err")) {
        logLevel = LL_Err;
    } else {
        printf("%s: level must be trace, debug, info, warn or err\n", funcName);
        iocshSetError(-1);
    }
}

static void createSaveListFromDbCallFunc(const iocshArgBuf* buf)
{
    constexpr const char* funcName = "createSaveListFromDb";
    if (!buf[0].sval) {
        printf("USAGE: %s monitorSetName\n", funcName);
        iocshSetError(-1);
        return;
    }

    LOG_INFO("%s: Starting lookup of EPICS PVs...\n", funcName);

    epicsTimeStamp start, end;
    epicsTimeGetCurrent(&start);

    auto ms = findMonitorSet(buf[0].sval);
    if (!ms) {
        printf("%s: No such monitor set '%s'\n", funcName, buf[0].sval);
        iocshSetError(-1);
        return;
    }

    DBENTRY dbe = {0};
    dbInitEntry(pdbbase, &dbe);
    for (long stat = dbFirstRecordType(&dbe); stat == 0; stat = dbNextRecordType(&dbe)) {
        for (stat = dbFirstRecord(&dbe); stat == 0; stat = dbNextRecord(&dbe)) {
            auto* recName = dbGetRecordName(&dbe);
            tokenizeAndAdd(recName, dbGetInfo(&dbe, "autosaveFields"), ms->pvList); // Backwards compat
            tokenizeAndAdd(recName, dbGetInfo(&dbe, "saveFields"), ms->pvList);
        }
    }
    dbFinishEntry(&dbe);

    epicsTimeGetCurrent(&end);
    LOG_INFO("%s: Completed lookup in %.2f seconds\n", funcName, epicsTimeDiffInSeconds(&end, &start));
}


void registerFuncs()
{
    /* createSaveList */
    {
        static iocshArg arg0 = {"setName", iocshArgString};
        static iocshArg arg1 = {"rate", iocshArgDouble};
        static const iocshArg* args[] = {&arg0, &arg1};
        static iocshFuncDef funcDef = {"createSaveList", 2, args};
        iocshRegister(&funcDef, createSaveListCallFunc);
    }

    /* addSaveListIO */
    {
        static iocshArg arg0 = {"setName", iocshArgString};
        static iocshArg arg1 = {"ioName", iocshArgString};
        static const iocshArg* args[] = {&arg0, &arg1};
        static iocshFuncDef funcDef = {"addSaveListIO", 2, args};
        iocshRegister(&funcDef, addSaveListIOCallFunc);
    }

    /* addSaveListPv */
    {
        static iocshArg arg0 = {"setName", iocshArgString};
        static iocshArg arg1 = {"pvNameRegexp", iocshArgString};
        static const iocshArg* args[] = {&arg0, &arg1};
        static iocshFuncDef funcDef = {"addSaveListPv", 2, args};
        iocshRegister(&funcDef, addSaveListPvCallFunc);
    }

    /* setSaveListRestoreStage */
    {
        static iocshArg arg0 = {"setName", iocshArgString};
        static iocshArg arg1 = {"stage", iocshArgString};
        static const iocshArg* args[] = {&arg0, &arg1};
        static iocshFuncDef funcDef = {"setSaveListRestoreStage", 2, args};
        iocshRegister(&funcDef, setSaveListRestoreStageCallFunc);
    }

    /* pvSave_ShowChannels */
    {
        static iocshArg arg0 = {"setName", iocshArgString};
        static iocshArg arg1 = {"filter", iocshArgString};
        static const iocshArg* args[] = {&arg0, &arg1};
        static iocshFuncDef funcDef = {"pvSave_ShowChannels", 2, args};
        iocshRegister(&funcDef, pvSave_ShowChannelsCallFunc);
    }

    /* addSaveListPvsFromFileCallFunc */
    {
        static iocshArg arg0 = {"pvSetName", iocshArgString};
        static iocshArg arg1 = {"file", iocshArgString};
        static iocshArg arg2 = {"macroString", iocshArgString};
        static const iocshArg* args[] = {&arg0, &arg1, &arg2};
        static iocshFuncDef funcDef = {"addSaveListPvsFromFile", 3, args};
        iocshRegister(&funcDef, addSaveListPvsFromFileCallFunc);
    }

    /* pvSave_ShowSaveLists */
    {
        static const iocshFuncDef funcDef = {"pvSave_ShowSaveLists", 0, nullptr};
        iocshRegister(&funcDef, pvSave_ShowSaveListsCallFunc);
    }

    /* pvSave_SetThreadPrio */
    {
        static iocshArg arg0 = {"priority", iocshArgString};
        static const iocshArg* args[] = {&arg0};
        static iocshFuncDef funcDef = {"pvSave_SetThreadPrio", 1, args};
        iocshRegister(&funcDef, pvSave_SetThreadPrioCallFunc);
    }

    /* pvSave_Save */
    {
        static iocshFuncDef funcDef = {"pvSave_Save", 0, NULL};
        iocshRegister(&funcDef, pvSave_SaveCallFunc);
    }
    
    /* pvSave_SetLogLevel */
    {
        static iocshArg arg0 = {"level", iocshArgString};
        static const iocshArg* args[] = {&arg0};
        static iocshFuncDef funcDef = {"pvSave_SetLogLevel", 1, args};
        iocshRegister(&funcDef, pvSave_SetLogLevelCallFunc);
    }

    /* createSaveListFromDb */
    {
        static iocshArg arg0 = {"monitorSet", iocshArgString};
        static const iocshArg* args[] = {&arg0};
        static iocshFuncDef funcDef = {"createSaveListFromDb", 1, args};
        iocshRegister(&funcDef, createSaveListFromDbCallFunc);
    }

    initHookRegister(pvsInitHook);
}

epicsExportRegistrar(registerFuncs);
