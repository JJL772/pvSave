/**
 * ----------------------------------------------------------------------------
 * Company    : SLAC National Accelerator Laboratory
 * ----------------------------------------------------------------------------
 * Description: Serialization helpers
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

#include <stdlib.h>
#include <string.h>
#include <unordered_map>

#include "epicsStdlib.h"
#include "epicsAssert.h"

#include "pvsave/serialize.h"
#include "pvsave/utility.h"

using namespace pvsave;

template<typename T> int parseValue(const char* str, T* out);
template<> int parseValue<epicsInt8>(const char* str, epicsInt8* out) { return epicsParseInt8(str, out, 10, nullptr); }
template<> int parseValue<epicsInt16>(const char* str, epicsInt16* out) { return epicsParseInt16(str, out, 10, nullptr); }
template<> int parseValue<epicsInt32>(const char* str, epicsInt32* out) { return epicsParseInt32(str, out, 10, nullptr); }
template<> int parseValue<epicsInt64>(const char* str, epicsInt64* out) { return epicsParseInt64(str, out, 10, nullptr); }
template<> int parseValue<epicsUInt8>(const char* str, epicsUInt8* out) { return epicsParseUInt8(str, out, 10, nullptr); }
template<> int parseValue<epicsUInt16>(const char* str, epicsUInt16* out) { return epicsParseUInt16(str, out, 10, nullptr); }
template<> int parseValue<epicsUInt32>(const char* str, epicsUInt32* out) { return epicsParseUInt32(str, out, 10, nullptr); }
template<> int parseValue<epicsUInt64>(const char* str, epicsUInt64* out) { return epicsParseUInt64(str, out, 10, nullptr); }
template<> int parseValue<epicsFloat32>(const char* str, epicsFloat32* out) { return epicsParseFloat32(str, out, nullptr); }
template<> int parseValue<epicsFloat64>(const char* str, epicsFloat64* out) { return epicsParseFloat64(str, out, nullptr); }

// FIXME: Workaround for conflicting typedefs when epicsUint64 == uint64_t (may be ul, ull depending on arch)
// Pointer size check works with RTEMS 6 GCC 13.2.0, probably works with older GCCs too.
#if __SIZEOF_POINTER__ == 8
template<> int parseValue<uint64_t>(const char* str, uint64_t* out) {
    *out = strtoul(str, nullptr, 10);
    return errno;
}

template<> int parseValue<int64_t>(const char* str, int64_t* out) {
    *out = strtoul(str, nullptr, 10);
    return errno;
}
#endif

int translateEscape(int c) {
    switch(c) {
    case 'a': return '\a';
    case 'b': return '\b';
    case 'e': return '\e';
    case 'f': return '\f';
    case 'n': return '\n';
    case 'r': return '\r';
    case 't': return '\t';
    case 'v': return '\v';
    case '\\': return '\\';
    case '\'': return '\'';
    case '"': return '"';
    case '?': return '?';
    case ' ': return ' ';
    default:
        return 0;
    }
}

const char* pvsave::parseString(const char* pstr, std::string& out) {
    bool q = false;
    const char* s = pstr;
    if (*s == '\"') {
        s++;
        q = true;
    }

    out.reserve(strlen(pstr));
    for (; *s; s++) {
        if (*s == '\\') {
            ++s;
            if (isspace(*s)) {
                out.push_back(*s);
                continue;
            }
            int e = translateEscape(*s);
            if (e) {
                out.push_back(e);
                continue;
            }
            return pstr;
        }
        else if (*s == '"') {
            ++s;
            return s;
        }
        else {
            out.push_back(*s);
        }
    }

    return q ? pstr : s;
}

void pvsave::pindent(FILE* fp, int indent) {
    for (int i = 0; i < indent; ++i)
        fputc(' ', fp);
}

static constexpr struct { const char* name; dbfType type; } STR_TO_DBTYPE[] =
{
    { "string",    DBF_STRING },
    { "int8_t",    DBF_CHAR },
    { "uint8_t",   DBF_UCHAR },
    { "int16_t",   DBF_SHORT },
    { "uint16_t",  DBF_USHORT },
    { "int32_t",   DBF_LONG },
    { "uint32_t",  DBF_ULONG },
    { "int64_t",   DBF_INT64 },
    { "uint64_t",  DBF_UINT64 },
    { "float32",   DBF_FLOAT },
    { "float64",   DBF_DOUBLE },
    { "enum",      DBF_ENUM },
    { "menu",      DBF_MENU },
    { "device",    DBF_DEVICE },
    { "inlnk",     DBF_INLINK },
    { "outlnk",    DBF_OUTLINK },
    { "fwdlnk",    DBF_FWDLINK },
    { "noaccess",  DBF_NOACCESS }
};

static constexpr const char* DBTYPE_TO_STR[] =
{
    "string",       /*DBF_STRING*/
    "int8_t",       /*DBF_CHAR*/
    "uint8_t",      /*DBF_UCHAR*/
    "int16_t",      /*DBF_SHORT*/
    "uint16_t",     /*DBF_USHORT*/
    "int32_t",      /*DBF_LONG*/
    "uint32_t",     /*DBF_ULONG*/
    "int64_t",      /*DBF_INT64*/
    "uint64_t",     /*DBF_UINT64*/
    "float32",      /*DBF_FLOAT*/
    "float64",      /*DBF_DOUBLE*/
    "enum",         /*DBF_ENUM*/
    "menu",         /*DBF_MENU*/
    "device",       /*DBF_DEVICE*/
    "inlnk",        /*DBF_INLINK*/
    "outlnk",       /*DBF_OUTLINK*/
    "fwdlnk",       /*DBF_FWDLINK*/
    "noaccess",     /*DBF_NOACCES*/
};

const char* pvsave::dbTypeString(dbfType ftype) {
    assert(ftype >= 0 && ftype < DBF_NTYPES);
    return DBTYPE_TO_STR[ftype];
}

dbfType pvsave::dbTypeFromString(const char* str) {
    for (auto& p : STR_TO_DBTYPE) {
        if (!strcmp(str, p.name))
            return p.type;
    }
    return DBF_NOACCESS;
}

static constexpr const char* TYPECODE_TO_STR[] =
{
	"void",     /*VOID = 0,*/
	"int8_t",   /*INT8,*/
    "uint8_t",  /*UINT8,*/
    "int16_t",  /*INT16,*/
    "uint16_t", /*UINT16,*/
	"int32_t",  /*INT32,*/
    "uint32_t", /*UINT32,*/
    "int64_t",  /*INT64,*/
    "uint64_t", /*UINT64,*/
	"string",   /*STRING,*/
    "float32",  /*FLOAT,*/
    "float64",  /*DOUBLE,*/
    "",         /*POINTER,*/
    "",         /*REFERENCE,*/
    "",         /*CHAR,*/
    "",         /*CSTRING,*/
	"",         /*OTHER,*/
};

const char* pvsave::typeCodeString(ETypeCode code) {
	return TYPECODE_TO_STR[(int)code];
}

static constexpr struct { const char* ps; pvsave::ETypeCode c; } STR_TO_TYPECODE[] =
{
	{ "void",     pvsave::ETypeCode::VOID },
	{ "int8_t",   pvsave::ETypeCode::INT8 },
    { "uint8_t",  pvsave::ETypeCode::UINT8 },
    { "int16_t",  pvsave::ETypeCode::INT16 },
    { "uint16_t", pvsave::ETypeCode::UINT16 },
	{ "int32_t",  pvsave::ETypeCode::INT32 },
    { "uint32_t", pvsave::ETypeCode::UINT32 },
    { "int64_t",  pvsave::ETypeCode::INT64 },
    { "uint64_t", pvsave::ETypeCode::UINT64 },
	{ "string",   pvsave::ETypeCode::STRING },
    { "float32",  pvsave::ETypeCode::FLOAT },
    { "float64",  pvsave::ETypeCode::DOUBLE },
    //{ "", /*POINTER,*/ },
    //{ "", /*REFERENCE,*/ },
    //{ "", /*CHAR,*/ },
    //{ "", /*CSTRING,*/ },
	//{ "", /*OTHER,*/ },
};

std::pair<bool, pvsave::ETypeCode> pvsave::typeCodeFromString(const char* str) {
    for (auto& p : STR_TO_TYPECODE) {
        if (!strcmp(p.ps, str))
            return {true, p.c};
    }
    return {false, ETypeCode::VOID};
}

template<typename T>
void parseNumericDataFromString(pvsave::Data& out, const char* string, size_t len) {
    // Numeric data is usually shorter, so it's fast enough (and easier!) to null terminate a copy.
    char data[128];
    strncpy(data, string, min(sizeof(data)-1, len));
    data[min(len, sizeof(data)-1)] = 0;

    out.construct<T>();
    if (parseValue(data, out.get<T>()) != 0) {
        out.clear();
    }
}

std::pair<bool, pvsave::Data> pvsave::dataParseString(const char* pstring, size_t len, ETypeCode expected) {
    Data d {};
    switch(expected) {
    case ETypeCode::INT8:
        parseNumericDataFromString<int8_t>(d, pstring, len); break;
    case ETypeCode::UINT8:
        parseNumericDataFromString<uint8_t>(d, pstring, len); break;
    case ETypeCode::INT16:
        parseNumericDataFromString<int16_t>(d, pstring, len); break;
    case ETypeCode::UINT16:
        parseNumericDataFromString<uint16_t>(d, pstring, len); break;
    case ETypeCode::INT32:
        parseNumericDataFromString<int32_t>(d, pstring, len); break;
    case ETypeCode::UINT32:
        parseNumericDataFromString<uint32_t>(d, pstring, len); break;
    case ETypeCode::INT64:
        parseNumericDataFromString<int64_t>(d, pstring, len); break;
    case ETypeCode::UINT64:
        parseNumericDataFromString<uint64_t>(d, pstring, len); break;
    case ETypeCode::FLOAT:
        parseNumericDataFromString<float>(d, pstring, len); break;
    case ETypeCode::DOUBLE:
        parseNumericDataFromString<double>(d, pstring, len); break;
    case ETypeCode::STRING:
        d.construct<std::string>(pstring, len); break;
    default: break;
    }
    return {d.type_code() != ETypeCode::VOID, d};
}

bool pvsave::dataToString(const Data& data, char* outBuf, size_t bufLen) {
    switch(data.type_code()) {
    case ETypeCode::INT8:
        snprintf(outBuf, bufLen, "%d", data.value<int8_t>()); break;
    case ETypeCode::UINT8:
        snprintf(outBuf, bufLen, "%d", data.value<uint8_t>()); break;
    case ETypeCode::INT16:
        snprintf(outBuf, bufLen, "%d", data.value<int16_t>()); break;
    case ETypeCode::UINT16:
        snprintf(outBuf, bufLen, "%d", data.value<uint16_t>()); break;
    case ETypeCode::INT32:
        snprintf(outBuf, bufLen, "%d", data.value<int32_t>()); break;
    case ETypeCode::UINT32:
        snprintf(outBuf, bufLen, "%u", data.value<uint32_t>()); break;
    case ETypeCode::INT64:
        snprintf(outBuf, bufLen, "%ld", data.value<int64_t>()); break;
    case ETypeCode::UINT64:
        snprintf(outBuf, bufLen, "%lu", data.value<uint64_t>()); break;
    case ETypeCode::FLOAT:
        snprintf(outBuf, bufLen, "%.17g", data.value<float>()); break;
    case ETypeCode::DOUBLE:
        snprintf(outBuf, bufLen, "%.17g", data.value<double>()); break;
    case ETypeCode::STRING:
        snprintf(outBuf, bufLen, "%s", data.value<std::string>().c_str());
        outBuf[bufLen-1] = 0;
        break;
    default:
        return false;
    }
    return true;
}