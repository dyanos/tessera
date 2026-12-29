#include "codegen.h"

#include "ImportNode.h"
#include "ASTVisitor.h"

#include "module_loader.h"
#include <iostream>


void ImportNode::accept(ASTVisitor& visitor) {
    visitor.visit(*this);
}

llvm::Value* ImportNode::codegen() {
	ModuleLoader moduleLoader;
    auto moduleSymbols = moduleLoader.loadModule(path);
    if (moduleSymbols) {
        //  ?  ? ?
        tessera::currentSession().codegen().symbolTable.merge(*moduleSymbols);
    }
    else {
        auto& error = tessera::codegenError();
        error << "Error: Failed to import module ";
        for (const auto& p : path) {
            error << p << ".";
        }
        error << std::endl;
        return nullptr;
    }
    return nullptr;
}
