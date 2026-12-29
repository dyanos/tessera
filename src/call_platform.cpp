#include "compiler_session.h"
#include "call_ir_internal.h"
#include "codegen.h"
#include "dict_support.h"
#include "fixed_integer_ir.h"
#include "LambdaExpressionNode.h"
#include "TensorRuntime.h"
#include "type_checker.h"

#include <iostream>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>

namespace call_ir {
llvm::Value* codegenNativeIOCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues,
    const std::vector<std::unique_ptr<Type>>& argTypes) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* f64Ty = llvm::Type::getDoubleTy(cg.context);
    auto* voidTy = llvm::Type::getVoidTy(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    if (functionName == "print" || functionName == "println") {
        for (size_t i = 0; i < argValues.size(); ++i) {
            const Type* argType = i < argTypes.size() ? argTypes[i].get() : nullptr;
            if (argType && argType->isStringTy()) {
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_string", voidTy, {i8PtrTy}),
                    {asCStringPointer(cg, argValues[i])});
            }
            else if (argType && fixedIntegerWidth(argType->getName())) {
                auto* text = fixedIntegerString(cg, argValues[i], argType->getName());
                cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_print_string", voidTy, {i8PtrTy}), {text});
            }
            else if (argType && argType->isCharTy()) {
                llvm::Value* value = argValues[i]->getType()->isIntegerTy(8)
                    ? argValues[i]
                    : cg.builder.CreateTrunc(argValues[i], i8Ty, "print.char");
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_char", voidTy, {i8Ty}),
                    {value});
            }
            else if (argType && (argType->getName() == "Boolean" || argType->getName() == "Bool")) {
                llvm::Value* value = argValues[i]->getType()->isIntegerTy(32)
                    ? argValues[i]
                    : cg.builder.CreateZExt(argValues[i], i32Ty, "print.bool");
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_bool", voidTy, {i32Ty}),
                    {value});
            }
            else if (argType && argType->isFloatTy() && argValues[i]->getType()->isFloatTy()) {
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_float", voidTy, {argValues[i]->getType()}),
                    {argValues[i]});
            }
            else if (argType && (argType->isFloatTy() || argType->isDoubleTy())) {
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_double", voidTy, {f64Ty}),
                    {coerceMathValueToDouble(cg, argValues[i])});
            }
            else if (argType && (isDictType(argType) || isSetType(argType)) && argValues[i]->getType()->isPointerTy()) {
                // Print a dictionary as Python's dict repr: {'a': 1, 'b': [2, 3]}.
                llvm::Value* handle = argValues[i];
                if (auto* slot = llvm::dyn_cast<llvm::AllocaInst>(handle)) {
                    if (slot->getAllocatedType()->isPointerTy()) handle = cg.builder.CreateLoad(i8PtrTy, slot, "dict.load");
                }
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_string", voidTy, {i8PtrTy}),
                    {codegenDictToString(handle)});
            }
            else if (argType && argType->getName() == "Nat" && argValues[i]->getType()->isPointerTy()) {
                // Print a Nat by its exact decimal expansion.
                llvm::Value* text = cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_bigint_to_string", i8PtrTy, {i8PtrTy}),
                    {argValues[i]});
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_string", voidTy, {i8PtrTy}),
                    {text});
            }
            else {
                cg.builder.CreateCall(
                    getOrCreateRuntimeFunction(cg, "csec_print_i64", voidTy, {i64Ty}),
                    {coerceMathValueToI64(cg, argValues[i])});
            }
        }
        if (functionName == "println") {
            cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_print_newline", voidTy, {}), {});
        }
        return nullptr;
    }

    if (!argValues.empty()) {
        std::cerr << "Error: Native input function '" << functionName << "' does not take arguments" << std::endl;
        return nullptr;
    }

    if (functionName == "readLine") {
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_read_line", i8PtrTy, {}), {}, "readline");
    }

    if (functionName == "readChar") {
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_read_char", i8Ty, {}), {}, "readchar");
    }

    if (functionName == "readInt") {
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_read_int", i32Ty, {}), {}, "readint");
    }

    if (functionName == "readDouble") {
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_read_double", f64Ty, {}), {}, "readdouble");
    }

    return nullptr;
}

llvm::Value* codegenNativeNetworkCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues,
    const std::vector<std::unique_ptr<Type>>& argTypes) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    if (functionName == "tcpConnect") {
        if (argValues.size() != 2) {
            std::cerr << "Error: tcpConnect(host, port) requires two arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_connect", i64Ty, {i8PtrTy, i32Ty}),
            {asCStringPointer(cg, argValues[0]), cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[1]), i32Ty, "net.port")},
            "net.connect");
    }

    if (functionName == "tcpListen") {
        if (argValues.size() != 3) {
            std::cerr << "Error: tcpListen(host, port, backlog) requires three arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_listen", i64Ty, {i8PtrTy, i32Ty, i32Ty}),
            {
                asCStringPointer(cg, argValues[0]),
                cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[1]), i32Ty, "net.port"),
                cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[2]), i32Ty, "net.backlog")
            },
            "net.listen");
    }

    if (functionName == "tcpAccept") {
        if (argValues.size() != 1) {
            std::cerr << "Error: tcpAccept(socket) requires one argument" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_accept", i64Ty, {i64Ty}),
            {coerceMathValueToI64(cg, argValues[0])},
            "net.accept");
    }

    if (functionName == "tcpSend") {
        if (argValues.size() != 2) {
            std::cerr << "Error: tcpSend(socket, data) requires two arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_send", i32Ty, {i64Ty, i8PtrTy}),
            {coerceMathValueToI64(cg, argValues[0]), asCStringPointer(cg, argValues[1])},
            "net.send");
    }

    if (functionName == "tcpRecv") {
        if (argValues.size() != 2) {
            std::cerr << "Error: tcpRecv(socket, maxBytes) requires two arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_recv", i8PtrTy, {i64Ty, i32Ty}),
            {coerceMathValueToI64(cg, argValues[0]), cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[1]), i32Ty, "net.maxbytes")},
            "net.recv");
    }

    if (functionName == "tcpClose") {
        if (argValues.size() != 1) {
            std::cerr << "Error: tcpClose(socket) requires one argument" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_tcp_close", i32Ty, {i64Ty}),
            {coerceMathValueToI64(cg, argValues[0])},
            "net.close");
    }

    return nullptr;
}

llvm::Value* codegenNativePosixCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    auto asI32 = [&](llvm::Value* value, const char* name = "posix.i32") -> llvm::Value* {
        llvm::Value* i64Value = coerceMathValueToI64(cg, value);
        return cg.builder.CreateTrunc(i64Value, i32Ty, name);
    };

    auto requireArgCount = [&](size_t expected) -> bool {
        if (argValues.size() == expected) return true;
        std::cerr << "Error: " << functionName << " requires " << expected << " argument(s)" << std::endl;
        return false;
    };

    auto noArgIntConstant = [&](const std::string& runtimeName) -> llvm::Value* {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, runtimeName, i32Ty, {}), {}, "posix.const");
    };

    if (functionName == "posixFlagReadOnly") return noArgIntConstant("csec_posix_flag_read_only");
    if (functionName == "posixFlagWriteOnly") return noArgIntConstant("csec_posix_flag_write_only");
    if (functionName == "posixFlagReadWrite") return noArgIntConstant("csec_posix_flag_read_write");
    if (functionName == "posixFlagCreate") return noArgIntConstant("csec_posix_flag_create");
    if (functionName == "posixFlagTruncate") return noArgIntConstant("csec_posix_flag_truncate");
    if (functionName == "posixFlagAppend") return noArgIntConstant("csec_posix_flag_append");
    if (functionName == "posixSeekSet") return noArgIntConstant("csec_posix_seek_set");
    if (functionName == "posixSeekCur") return noArgIntConstant("csec_posix_seek_cur");
    if (functionName == "posixSeekEnd") return noArgIntConstant("csec_posix_seek_end");
    if (functionName == "posixAccessExists") return noArgIntConstant("csec_posix_access_exists");
    if (functionName == "posixAccessRead") return noArgIntConstant("csec_posix_access_read");
    if (functionName == "posixAccessWrite") return noArgIntConstant("csec_posix_access_write");
    if (functionName == "posixAccessExecute") return noArgIntConstant("csec_posix_access_execute");

    if (functionName == "posixOpen") {
        if (!requireArgCount(3)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_open", i32Ty, {i8PtrTy, i32Ty, i32Ty}),
            {asCStringPointer(cg, argValues[0]), asI32(argValues[1], "posix.open.flags"), asI32(argValues[2], "posix.open.mode")},
            "posix.open");
    }

    if (functionName == "posixRead") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_read", i8PtrTy, {i32Ty, i32Ty}),
            {asI32(argValues[0], "posix.read.fd"), asI32(argValues[1], "posix.read.max")},
            "posix.read");
    }

    if (functionName == "posixWrite") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_write", i32Ty, {i32Ty, i8PtrTy}),
            {asI32(argValues[0], "posix.write.fd"), asCStringPointer(cg, argValues[1])},
            "posix.write");
    }

    if (functionName == "posixClose") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_close", i32Ty, {i32Ty}),
            {asI32(argValues[0], "posix.close.fd")},
            "posix.close");
    }

    if (functionName == "posixLseek") {
        if (!requireArgCount(3)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_lseek", i64Ty, {i32Ty, i64Ty, i32Ty}),
            {asI32(argValues[0], "posix.lseek.fd"), coerceMathValueToI64(cg, argValues[1]), asI32(argValues[2], "posix.lseek.whence")},
            "posix.lseek");
    }

    if (functionName == "posixUnlink") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_unlink", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "posix.unlink");
    }

    if (functionName == "posixRename") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_rename", i32Ty, {i8PtrTy, i8PtrTy}),
            {asCStringPointer(cg, argValues[0]), asCStringPointer(cg, argValues[1])},
            "posix.rename");
    }

    if (functionName == "posixMkdir") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_mkdir", i32Ty, {i8PtrTy, i32Ty}),
            {asCStringPointer(cg, argValues[0]), asI32(argValues[1], "posix.mkdir.mode")},
            "posix.mkdir");
    }

    if (functionName == "posixRmdir") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_rmdir", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "posix.rmdir");
    }

    if (functionName == "posixChdir") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_chdir", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "posix.chdir");
    }

    if (functionName == "posixGetcwd") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_posix_getcwd", i8PtrTy, {}), {}, "posix.getcwd");
    }

    if (functionName == "posixAccess") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_access", i32Ty, {i8PtrTy, i32Ty}),
            {asCStringPointer(cg, argValues[0]), asI32(argValues[1], "posix.access.mode")},
            "posix.access");
    }

    if (functionName == "posixGetenv") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_getenv", i8PtrTy, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "posix.getenv");
    }

    if (functionName == "posixSetenv") {
        if (!requireArgCount(3)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_setenv", i32Ty, {i8PtrTy, i8PtrTy, i32Ty}),
            {asCStringPointer(cg, argValues[0]), asCStringPointer(cg, argValues[1]), asI32(argValues[2], "posix.setenv.overwrite")},
            "posix.setenv");
    }

    if (functionName == "posixUnsetenv") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_unsetenv", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "posix.unsetenv");
    }

    if (functionName == "posixSleep") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_posix_sleep", i32Ty, {i32Ty}),
            {asI32(argValues[0], "posix.sleep.seconds")},
            "posix.sleep");
    }

    if (functionName == "posixTime") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_posix_time", i64Ty, {}), {}, "posix.time");
    }

    if (functionName == "posixErrno") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_posix_errno", i32Ty, {}), {}, "posix.errno");
    }

    return nullptr;
}

llvm::Value* codegenNativeMicrothreadCall(
    const std::string& functionName,
    const std::vector<std::unique_ptr<ASTNode>>& arguments,
    const std::vector<llvm::Value*>& argValues) {
    auto& cg = tessera::currentSession().codegen();
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* voidTy = llvm::Type::getVoidTy(cg.context);
    auto* opaquePtr = llvm::PointerType::getUnqual(cg.context);
    auto requireArgCount = [&](size_t count) {
        if (argValues.size() == count) return true;
        std::cerr << "Error: " << functionName << "() requires " << count << " argument(s)" << std::endl;
        return false;
    };
    auto asPid = [&](llvm::Value* value) {
        return cg.builder.CreateTrunc(coerceMathValueToI64(cg, value), i32Ty, "proc.pid");
    };
    auto asMessageResult = [&](llvm::Value* raw) {
        return cg.builder.CreateTrunc(raw, i32Ty, "proc.msg");
    };

    if (functionName == "spawn" || functionName == "threadStart") {
        if (!requireArgCount(1)) return nullptr;
        llvm::Value* closure = argValues[0];
        if (!closure || !closure->getType()->isPointerTy()) {
            std::cerr << "Error: " << functionName << "() expects a zero-argument lambda or function" << std::endl;
            return nullptr;
        }
        // Closures are { code, env }. The runtime copies `envSize` bytes of the environment so the
        // child shares nothing with (and does not depend on) the spawning frame.
        auto* closureType = llvm::StructType::get(cg.context, { opaquePtr, opaquePtr });
        llvm::Value* code = cg.builder.CreateLoad(opaquePtr,
            cg.builder.CreateStructGEP(closureType, closure, 0, "spawn.code.ptr"), "spawn.code");
        llvm::Value* env = cg.builder.CreateLoad(opaquePtr,
            cg.builder.CreateStructGEP(closureType, closure, 1, "spawn.env.ptr"), "spawn.env");
        // sizeof(env) as a constant expression, resolved with the target's data layout.
        llvm::Constant* envSizeValue = llvm::ConstantInt::get(i64Ty, 0);
        if (auto* lambda = dynamic_cast<LambdaExpressionNode*>(arguments[0].get())) {
            if (lambda->environmentType) {
                envSizeValue = llvm::ConstantExpr::getPtrToInt(llvm::ConstantExpr::getGetElementPtr(lambda->environmentType,
                    llvm::ConstantPointerNull::get(opaquePtr), llvm::ArrayRef<llvm::Constant*>{ llvm::ConstantInt::get(i32Ty, 1) }), i64Ty);
            }
        }
        auto* spawned = dynamic_cast<LambdaExpressionNode*>(arguments[0].get());
        const bool retainsClosure = spawned && spawned->escapes && spawned->generatedFunction && isStrictOwnership();
        if (retainsClosure) {
            llvm::Function* target = spawned->generatedFunction;
            auto& taskWrapperCount = tessera::currentSession().names.taskWrapper;
            llvm::Function* wrapper = llvm::Function::Create(
                llvm::FunctionType::get(target->getReturnType(), { opaquePtr }, false), llvm::Function::InternalLinkage,
                "__csec_closure_task." + std::to_string(taskWrapperCount++), cg.module.get());
            {
                llvm::IRBuilderBase::InsertPointGuard guard(cg.builder);
                cg.builder.SetCurrentDebugLocation(llvm::DebugLoc());
                cg.builder.SetInsertPoint(llvm::BasicBlock::Create(cg.context, "entry", wrapper));
                llvm::Value* held = cg.builder.CreateLoad(opaquePtr, wrapper->getArg(0), "task.closure");
                llvm::Value* heldEnv = cg.builder.CreateLoad(opaquePtr, cg.builder.CreateStructGEP(closureType, held, 1), "task.env");
                llvm::Value* result = cg.builder.CreateCall(target, { heldEnv });
                cg.releaseString(held);
                if (target->getReturnType()->isVoidTy()) cg.builder.CreateRetVoid();
                else cg.builder.CreateRet(result);
            }
            llvm::Value* box = cg.createEntryAlloca(opaquePtr, "task.closure.box");
            cg.builder.CreateStore(closure, box);
            cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_rc_retain", llvm::Type::getVoidTy(cg.context), {opaquePtr}), {closure});
            code = wrapper;
            env = box;
            envSizeValue = llvm::ConstantInt::get(i64Ty, 8);
        }
        const bool isThread = functionName == "threadStart";
        auto* resultType = isThread ? i64Ty : i32Ty;
        llvm::Value* started = cg.builder.CreateCall(getOrCreateRuntimeFunction(
            cg, isThread ? "csec_thread_start" : "csec_process_spawn", resultType, {opaquePtr, opaquePtr, i64Ty}),
            {code, env, envSizeValue}, isThread ? "thread.start" : "proc.spawn");
        if (retainsClosure) {
            auto* function = cg.builder.GetInsertBlock()->getParent();
            auto* failed = llvm::BasicBlock::Create(cg.context, "task.start.failed", function);
            auto* done = llvm::BasicBlock::Create(cg.context, "task.start.done", function);
            cg.builder.CreateCondBr(cg.builder.CreateICmpEQ(started, llvm::ConstantInt::get(resultType, 0)), failed, done);
            cg.builder.SetInsertPoint(failed);
            cg.releaseString(closure);
            cg.builder.CreateBr(done);
            cg.builder.SetInsertPoint(done);
        }
        return started;
    }
    if (functionName == "self") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_process_self", i32Ty, {}), {}, "proc.self");
    }
    if (functionName == "send") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_process_send", i32Ty, {i32Ty, i64Ty}),
            {asPid(argValues[0]), coerceMathValueToI64(cg, argValues[1])}, "proc.send");
    }
    if (functionName == "receive") {
        if (!requireArgCount(0)) return nullptr;
        return asMessageResult(cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_process_receive", i64Ty, {}), {}, "proc.receive"));
    }
    if (functionName == "receiveTimeout") {
        if (!requireArgCount(2)) return nullptr;
        return asMessageResult(cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_process_receive_timeout", i64Ty, {i64Ty, i64Ty}),
            {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToI64(cg, argValues[1])}, "proc.receive.timeout"));
    }
    if (functionName == "yield") {
        if (!requireArgCount(0)) return nullptr;
        cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_process_yield", voidTy, {}), {});
        return llvm::ConstantInt::get(i32Ty, 0);
    }
    if (functionName == "isAlive") {
        if (!requireArgCount(1)) return nullptr;
        llvm::Value* raw = cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_process_alive", i32Ty, {i32Ty}), {asPid(argValues[0])}, "proc.alive.raw");
        return cg.builder.CreateICmpNE(raw, llvm::ConstantInt::get(i32Ty, 0), "proc.alive");
    }
    if (functionName == "monitor") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_process_monitor", i32Ty, {i32Ty, i64Ty}),
            {asPid(argValues[0]), coerceMathValueToI64(cg, argValues[1])}, "proc.monitor");
    }
    if (functionName == "mailboxSize") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_process_mailbox_size", i32Ty, {}), {}, "proc.mailbox");
    }
    if (functionName == "processCount") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_process_count", i32Ty, {}), {}, "proc.count");
    }
    if (functionName == "joinProcesses") {
        if (!requireArgCount(0)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_process_join", i32Ty, {}), {}, "proc.join");
    }
    return nullptr;
}

llvm::Value* codegenNativeParallelCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* voidTy = llvm::Type::getVoidTy(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    if (functionName == "parallelThreads") {
        if (!argValues.empty()) {
            std::cerr << "Error: parallelThreads() does not take arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_parallel_get_num_threads", i32Ty, {}),
            {},
            "parallel.threads");
    }

    if (functionName == "setParallelThreads") {
        if (argValues.size() != 1) {
            std::cerr << "Error: setParallelThreads(count) requires one argument" << std::endl;
            return nullptr;
        }
        cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_parallel_set_num_threads", voidTy, {i32Ty}),
            {cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[0]), i32Ty, "parallel.thread.count")});
        return llvm::ConstantInt::get(i32Ty, 0);
    }

    if (functionName == "parallelBackendAvailable") {
        if (argValues.size() != 1) {
            std::cerr << "Error: parallelBackendAvailable(name) requires one argument" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_parallel_backend_available", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "parallel.backend.available");
    }

    if (functionName == "parallelBackendImplemented") {
        if (argValues.size() != 1) {
            std::cerr << "Error: parallelBackendImplemented(name) requires one argument" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_parallel_backend_implemented", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "parallel.backend.implemented");
    }

    return nullptr;
}

llvm::Value* codegenNativeSystemFileCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    auto requireArgCount = [&](size_t expected) -> bool {
        if (argValues.size() == expected) return true;
        std::cerr << "Error: " << functionName << " requires " << expected << " argument(s)" << std::endl;
        return false;
    };

    if (functionName == "systemFileReadAllText") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_file_read_all_text", i8PtrTy, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "file.read_all_text");
    }

    if (functionName == "systemFileWriteAllText") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_file_write_all_text", i32Ty, {i8PtrTy, i8PtrTy}),
            {asCStringPointer(cg, argValues[0]), asCStringPointer(cg, argValues[1])},
            "file.write_all_text");
    }

    if (functionName == "systemFileAppendAllText") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_file_append_all_text", i32Ty, {i8PtrTy, i8PtrTy}),
            {asCStringPointer(cg, argValues[0]), asCStringPointer(cg, argValues[1])},
            "file.append_all_text");
    }

    if (functionName == "systemFileExists") {
        if (!requireArgCount(1)) return nullptr;
        auto* raw = cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_file_exists", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "file.exists.i32");
        return cg.builder.CreateICmpNE(raw, llvm::ConstantInt::get(i32Ty, 0), "file.exists");
    }

    if (functionName == "systemFileDelete") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_file_delete", i32Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "file.delete");
    }

    return nullptr;
}

llvm::Value* codegenNativeDynamicLibraryCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& rawArgValues,
    const std::vector<std::unique_ptr<Type>>& argTypes) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i64Ty = llvm::Type::getInt64Ty(cg.context);
    auto* f64Ty = llvm::Type::getDoubleTy(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());
    std::vector<llvm::Value*> argValues = rawArgValues;
    for (size_t i = 0; i < argValues.size() && i < argTypes.size(); ++i) {
        if (!argValues[i] || !argValues[i]->getType()->isPointerTy()) continue;
        if (!argTypes[i] || argTypes[i]->isStringTy() || TensorRuntime::isTensorTypeName(argTypes[i]->getName())) continue;
        if (auto* valueType = cg.getLLVMType(argTypes[i].get())) {
            argValues[i] = cg.builder.CreateLoad(valueType, argValues[i], "dyn.arg.load");
        }
    }

    auto requireArgCount = [&](size_t expected) -> bool {
        if (argValues.size() == expected) return true;
        std::cerr << "Error: " << functionName << " requires " << expected << " argument(s)" << std::endl;
        return false;
    };

    if (functionName == "loadLibrary") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_load_library", i64Ty, {i8PtrTy}),
            {asCStringPointer(cg, argValues[0])},
            "dynlib.handle");
    }
    if (functionName == "getSymbol") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_get_symbol", i64Ty, {i64Ty, i8PtrTy}),
            {coerceMathValueToI64(cg, argValues[0]), asCStringPointer(cg, argValues[1])},
            "dynlib.symbol");
    }
    if (functionName == "closeLibrary") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_close_library", i32Ty, {i64Ty}),
            {coerceMathValueToI64(cg, argValues[0])},
            "dynlib.close");
    }
    if (functionName == "callNative0") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native0", i64Ty, {i64Ty}), {coerceMathValueToI64(cg, argValues[0])}, "native.call");
    }
    if (functionName == "callNative1") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native1", i64Ty, {i64Ty, i64Ty}), {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToI64(cg, argValues[1])}, "native.call");
    }
    if (functionName == "callNative2") {
        if (!requireArgCount(3)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native2", i64Ty, {i64Ty, i64Ty, i64Ty}), {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToI64(cg, argValues[1]), coerceMathValueToI64(cg, argValues[2])}, "native.call");
    }
    if (functionName == "callNative3") {
        if (!requireArgCount(4)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native3", i64Ty, {i64Ty, i64Ty, i64Ty, i64Ty}), {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToI64(cg, argValues[1]), coerceMathValueToI64(cg, argValues[2]), coerceMathValueToI64(cg, argValues[3])}, "native.call");
    }
    if (functionName == "callNativeDouble0") {
        if (!requireArgCount(1)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native_double0", f64Ty, {i64Ty}), {coerceMathValueToI64(cg, argValues[0])}, "native.dcall");
    }
    if (functionName == "callNativeDouble1") {
        if (!requireArgCount(2)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native_double1", f64Ty, {i64Ty, f64Ty}), {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToDouble(cg, argValues[1])}, "native.dcall");
    }
    if (functionName == "callNativeDouble2") {
        if (!requireArgCount(3)) return nullptr;
        return cg.builder.CreateCall(getOrCreateRuntimeFunction(cg, "csec_call_native_double2", f64Ty, {i64Ty, f64Ty, f64Ty}), {coerceMathValueToI64(cg, argValues[0]), coerceMathValueToDouble(cg, argValues[1]), coerceMathValueToDouble(cg, argValues[2])}, "native.dcall");
    }

    return nullptr;
}

llvm::Value* codegenNativeProcessCall(
    const std::string& functionName,
    const std::vector<llvm::Value*>& argValues) {
    auto& cg = tessera::currentSession().codegen();
    auto* i8Ty = llvm::Type::getInt8Ty(cg.context);
    auto* i32Ty = llvm::Type::getInt32Ty(cg.context);
    auto* i8PtrTy = llvm::PointerType::getUnqual(i8Ty->getContext());

    if (functionName == "commandLineArgCount") {
        if (!argValues.empty()) {
            std::cerr << "Error: commandLineArgCount() does not take arguments" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_command_line_arg_count", i32Ty, {}),
            {},
            "argv.count");
    }

    if (functionName == "commandLineArg") {
        if (argValues.size() != 1) {
            std::cerr << "Error: commandLineArg(index) requires one argument" << std::endl;
            return nullptr;
        }
        return cg.builder.CreateCall(
            getOrCreateRuntimeFunction(cg, "csec_command_line_arg", i8PtrTy, {i32Ty}),
            {cg.builder.CreateTrunc(coerceMathValueToI64(cg, argValues[0]), i32Ty, "argv.index")},
            "argv.value");
    }

    return nullptr;
}
}
