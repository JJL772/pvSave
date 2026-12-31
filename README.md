# pvSave

Modern plugin-based approach to saving/restoring EPICS PVs. Designed as a replacement for autosave, so there are numerous parallels in design.

Currently in an 'alpha' phase of development.

See the 'Issues' tab for a list of TODO items.

## Requirements

* Compiler with support for C++17

## Design

pvSave is designed with a plugin based architecture in mind. Instead of only supporting saves via file I/O stdlib funcs (i.e. fread/fwrite),
pvSave interacts with plugins that are responsible for I/O. pvSave has a built-in text file backend for saving to disk using standard C
stdio functions.

### Concepts

PVs that are to be saved are grouped into **save lists**. Each **save list** may have 1 or more **I/O backends** that can act as 
read-only, write-only or read/write storage.

**I/O backends** are responsible for serializing and de-serializing PV data. These backends may be provided by other EPICS modules (aka. plugins)
that are linked into your IOC application.

**PV** in this document refers to an individual field reference (i.e. MYRECORD.VAL or MYRECORD.HIGH).

#### Save Lists

Save lists contain the following:
- List of PVs tracked for saving
- List of I/O backends
- Monitor period
- Restore stage
  - The stage at which PV data is restored (i.e. before or after device/ioc init).

Save lists may have an arbitrary period, during which they save changed PVs.

Save lists must be created before iocInit. They may be created by loading list files (via )

## IOC Shell Functions

### `createSaveList(saveListName)`

Creates a new empty save list with the name `saveListName`.

### `createSaveListFromDb(saveListName)`

Creates a new save list named `saveListName` from the whole EPICS DB.

This will crawl all records looking for `info` nodes that describe saved fields. All of those
PVs will get put into `saveListName`.

### `addSaveListIO(saveListName, ioName)`

Adds a named IO backend to the save list.

### `addSaveListPv(saveListName, pv)`

Adds a single `pv` to the specified save list.

### `addSaveListPvsFromFile(saveListName, file, macros)`

Adds a list of PVs from `file` to the save list `saveListName`, optionally
with a macro substitution string applied to `file` on load.

### `setSaveListRestoreStage(saveListName, stage)`

Sets the save list `saveListName`'s restore stage to `stage`.

`stage` may be:
* `AfterInitDevSup` or `0` (same as autosave pass 0)
* `AfterInitDatabase` or `1` (same as autosave pass 1)
* `AfterIocRunning` or `2`

### `pvSave_ShowSaveLists()`

Lists all save lists and some info about them.

### `pvSave_ShowChannels(saveListName, filter)`

Shows all connected channels for the save list.

### `pvSave_SetThreadPrio(prio)`

Sets the pvSave thread priority.

`prio` may be:
* `min`
* `low`
* `med`
* `high`
* `max`
* `default` (the default thread prio)

### `pvSave_Save()`

Forces a save for all save lists.

### `pvSave_SetLogLevel(level)`

Sets the logging level

## Authoring Plugins

I/O backends should subclass `pvsave::SaveRestoreIO`.

Your EPICS module should also provide an IOCSH function to configure the IO backend.
The call func should instantiate your subclass with the 'name' parameter provided by the caller of the IOCSH function.

You do not need to track the resulting pointer, pvSave tracks all I/O backend instances itself.

Example:
```cpp
void ConfigureMyIOCallFunc(const iocshArgBuf *buf) {
    const char *ioName = buf[0].sval;
    ...
    new myIOBackend(ioName);
}
// registration code here...
```

pvSave will now know about your I/O backend instance with the name specified by the user.