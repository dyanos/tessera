#pragma once
#include <stdint.h>

#ifdef _WIN32
#ifdef TESS_SCRIPT_BUILD
#define TESS_SCRIPT_API __declspec(dllexport)
#else
#define TESS_SCRIPT_API __declspec(dllimport)
#endif
#else
#define TESS_SCRIPT_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TessScriptEngine TessScriptEngine;
typedef enum {
    TESS_ISOLATED = 0,
    TESS_RESTRICTED = 1,
    TESS_MEMORY_LIMITED = 2,
    TESS_FULL = 3
} TessIsolation;
typedef enum {
    TESS_SENSITIVE = 0,
    TESS_SAFE = 1
} TessAccess;
typedef int32_t (*TessUnary)(int32_t);
typedef int32_t (*TessContextUnary)(void*, int32_t);
typedef struct TessValue {
    char type;
    union { int32_t i; float f; double d; int32_t b; const char* s; int64_t o; const struct TessRecord* record; };
} TessValue;
typedef int (*TessCallback)(void*, const TessValue*, int32_t, TessValue*);
typedef struct TessField {
    const char* name;
    TessValue value;
} TessField;
typedef struct TessRecord {
    const TessField* fields;
    int32_t count;
} TessRecord;
typedef struct TessMember {
    const char* name;
    const char* signature;
    TessCallback callback;
    int access;
} TessMember;

TESS_SCRIPT_API TessScriptEngine* tess_script_create(void);
TESS_SCRIPT_API void* tess_script_object_ptr(const TessScriptEngine* engine, int64_t id);
TESS_SCRIPT_API TessScriptEngine* tess_script_create_with(int level);
TESS_SCRIPT_API void tess_script_close(TessScriptEngine* engine);
TESS_SCRIPT_API int tess_script_exec(TessScriptEngine* engine, const char* source);
TESS_SCRIPT_API int tess_script_eval(TessScriptEngine* engine, const char* expression, int32_t* result);
TESS_SCRIPT_API int tess_script_bind(TessScriptEngine* engine, const char* name, TessUnary fn, int access);
TESS_SCRIPT_API int tess_script_bind_context(TessScriptEngine* engine, const char* name, TessContextUnary fn, void* context, int access);
TESS_SCRIPT_API int tess_script_bind_typed(TessScriptEngine* engine, const char* name, const char* signature, TessCallback fn, void* context, int access);
TESS_SCRIPT_API int tess_script_eval_value(TessScriptEngine* engine, const char* expression, TessValue* result);
TESS_SCRIPT_API int tess_script_bind_value(TessScriptEngine* engine, const char* name, TessValue value, int access);
TESS_SCRIPT_API int tess_script_bind_struct(TessScriptEngine* engine, const char* name, const TessField* fields, int32_t count, int access);
TESS_SCRIPT_API int tess_script_bind_object(TessScriptEngine* engine, const char* name, void* object, const TessMember* members, int32_t count);
TESS_SCRIPT_API const char* tess_script_error(const TessScriptEngine* engine);

#ifdef __cplusplus
}
#endif
