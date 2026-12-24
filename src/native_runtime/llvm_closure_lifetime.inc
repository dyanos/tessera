static std::string csec_closure_track(int cursor, const std::string& value) {
    const auto slot = value + ".owner";
    return "  " + slot + " = call ptr @csec_selfhost_scope_slot(ptr %tess.managed.scope, i32 " +
        std::to_string(-1 - cursor) + ")\n  call void @csec_selfhost_scope_store(ptr " + slot + ", ptr " + value +
        ")\n  call void @csec_rc_release(ptr " + value + ")\n";
}

static std::string csec_closure_allocate(int cursor, const std::string& closure, const std::string& environment,
                                         bool hasCaptures, bool managed = false) {
    const auto block = "{ " + csec_lambda_closure_type_name(cursor) +
        (hasCaptures ? ", " + csec_lambda_environment_type_name(cursor) : "") + " }";
    std::string output = "  " + closure + ".bytes = ptrtoint ptr getelementptr (" + block + ", ptr null, i32 1) to i64\n";
    output += "  " + closure + " = call ptr @csec_alloc(i64 " + closure + ".bytes)\n";
    output += "  call void @csec_rc_adopt_with(ptr " + closure +
        ", ptr " + (managed ? "@csec_closure_drop_" + std::to_string(cursor) : "null") + ")\n";
    output += csec_closure_track(cursor, closure);
    if (hasCaptures)
        output += "  " + environment + " = getelementptr inbounds " + block + ", ptr " + closure + ", i32 0, i32 1\n";
    return output;
}

static std::string csec_closure_destructor(int cursor, const std::vector<int>& managed) {
    if (managed.empty()) return {};
    const auto env = csec_lambda_environment_type_name(cursor);
    const auto block = "{ " + csec_lambda_closure_type_name(cursor) + ", " + env + " }";
    std::string output = "define internal void @csec_closure_drop_" + std::to_string(cursor) + "(ptr %closure) {\nentry:\n";
    for (const auto index : managed) {
        const auto suffix = std::to_string(index);
        output += "  %field." + suffix + " = getelementptr inbounds " + block +
            ", ptr %closure, i32 0, i32 1, i32 " + suffix + "\n";
        output += "  %value." + suffix + " = load ptr, ptr %field." + suffix + "\n";
        output += "  call void @csec_rc_release(ptr %value." + suffix + ")\n";
    }
    return output + "  ret void\n}\n\n";
}

static std::string csec_closure_scoped(const std::string& definition, bool managedReturn) {
    if (definition.find("%tess.managed.scope") == std::string::npos && !managedReturn) return definition;
    char* scoped = csec_llvm_selfhost_scope(definition.c_str(), managedReturn);
    std::string output = scoped ? scoped : "";
    csecFree(scoped);
    return output;
}
