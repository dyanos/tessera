#pragma once

#include "macro_expander.h"
#include <cstdint>
#include <map>

namespace macros::detail {

using ProcList = const char* (*)();

const char* readProcList(ProcList list, const std::string& irPath, std::string& error);
std::map<std::string, uint64_t>& procEntries();
int64_t tess_ts_new();
void tess_ts_free(int64_t h);
int32_t tess_ts_len(int64_t h);
int32_t tess_ts_kind(int64_t h, int32_t i);
const char* tess_ts_text(int64_t h, int32_t i);
int32_t tess_ts_line(int64_t h, int32_t i);
void tess_ts_push(int64_t h, int32_t kind, const char* text);
void tess_ts_push_call_site(int64_t h, const char* text);
void tess_ts_push_from(int64_t h, int64_t from, int32_t i);
void tess_ts_append(int64_t h, int64_t other);
int64_t tess_ts_slice(int64_t h, int32_t from, int32_t to);
int64_t tess_ts_parse(const char* source);
int32_t tess_ts_split_count(int64_t h, const char* sep);
int64_t tess_ts_split_part(int64_t h, const char* sep, int32_t index);
const char* tess_ts_to_string(int64_t h);
void tess_ts_error(const char* message, int64_t h, int32_t i);
const char* tess_ts_struct_name(int64_t h, int32_t parent);
int32_t tess_ts_constructor_count(int64_t h);
int32_t tess_ts_field_count(int64_t h);
int32_t tess_ts_field_property(int64_t h, int32_t i, int32_t kind);
const char* tess_ts_field_type_arg(int64_t h, int32_t i, int32_t index);
const char* tess_ts_field(int64_t h, int32_t i, int32_t type);
std::vector<Token> invokeProc(const MacroDef& def, const std::vector<Token>& args, const std::vector<Token>& item,
                              uint32_t mark, const StructFields* fields);

}
