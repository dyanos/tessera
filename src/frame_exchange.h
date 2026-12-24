#pragma once
#include "frame_ir.h"
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/FileUtilities.h>
#include <llvm/Support/Program.h>
#include <llvm/Support/raw_ostream.h>
#include <fstream>

namespace frame {
inline void writeIR(llvm::StringRef path, const std::string& text, bool exclusive) {
    int fd;
    auto mode = exclusive ? llvm::sys::fs::CD_CreateNew : llvm::sys::fs::CD_OpenExisting;
    if (auto ec = llvm::sys::fs::openFileForWrite(path, fd, mode))
        throw std::runtime_error(ec.message());
    llvm::raw_fd_ostream out(fd, true);
    out << text;
    out.close();
    if (out.has_error()) {
        out.clear_error();
        throw std::runtime_error("IR write failed");
    }
}

inline void validate(const std::string& checker, const std::string& text, const std::string& expected) {
    llvm::SmallString<128> input, output;
    if (auto ec = llvm::sys::fs::createTemporaryFile("tess-frame", "ir", input))
        throw std::runtime_error(ec.message());
    llvm::FileRemover removeInput(input);
    if (auto ec = llvm::sys::fs::createTemporaryFile("tess-frame", "out", output))
        throw std::runtime_error(ec.message());
    llvm::FileRemover removeOutput(output);
    writeIR(input, text, false);
    llvm::StringRef args[] = {checker, input};
    std::optional<llvm::StringRef> redirects[] = {std::nullopt, output.str(), std::nullopt};
    if (llvm::sys::ExecuteAndWait(checker, args, std::nullopt, redirects, 30) != 0)
        throw std::runtime_error("checker failed or rejected F1");
    std::ifstream file(output.c_str());
    std::ostringstream reply;
    reply << file.rdbuf();
    if (!file || reply.str() != expected) throw std::runtime_error("checker response mismatch");
}
}
