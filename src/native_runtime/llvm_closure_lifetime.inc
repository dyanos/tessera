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

static std::string csec_llvm_scope_text(const std::string& input, bool managedReturn) {
    std::string output;
    for (size_t pos = 0; pos < input.size();) {
        size_t end = input.find('\n', pos);
        if (end == std::string::npos) end = input.size();
        const std::string line = input.substr(pos, end - pos);
        if (line.rfind("  ret ", 0) == 0) {
            const std::string result = managedReturn && line.rfind("  ret ptr ", 0) == 0 ? line.substr(10) : "null";
            output += "  call void @csec_selfhost_scope_end(ptr %tess.managed.scope, ptr " + result + ")\n";
        } else if (line.rfind("  br ", 0) == 0) {
            output += "  call void @csec_selfhost_scope_collect(ptr %tess.managed.scope)\n";
        }
        output += line;
        if (end < input.size()) output += '\n';
        if (line == "entry:") {
            output += "  %tess.managed.scope = call ptr @csec_selfhost_scope_begin()\n";
        }
        pos = end + 1;
    }
    return output;
}

char* csec_llvm_selfhost_scope(const char* definition, int managedReturn) {
    return csecCopyText(csec_llvm_scope_text(definition ? definition : "", managedReturn != 0));
}

static std::string csec_closure_scoped(std::string definition, bool managedReturn) {
    if (!managedReturn && definition.find("%tess.managed.scope") == std::string::npos) return definition;
    return csec_llvm_scope_text(definition, managedReturn);
}
