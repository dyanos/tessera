#pragma once

#include <llvm/ADT/StringRef.h>
#include <llvm/IR/Module.h>

#include <memory>
#include <optional>
#include <string>

namespace hot_reload {

inline constexpr char dispatchSymbol[] = "__tess_hot_dispatch";
inline constexpr char exportSymbol[] = "tess_hot_entry";

struct Partition {
    std::unique_ptr<llvm::Module> library;
    std::string stableIR;
};

std::optional<Partition> partition(llvm::Module& host, llvm::StringRef entry,
                                   std::string& error, bool& restartRequired);

}
