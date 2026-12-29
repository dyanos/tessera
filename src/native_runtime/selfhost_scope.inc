namespace {
struct SelfhostScope {
    std::unordered_map<int, void*> slots;
    std::vector<void*> temporaries;
    std::vector<void*> ranges;
};
}

void* csec_selfhost_scope_begin() {
    return new SelfhostScope();
}

void csec_selfhost_scope_track(void* frame, void* value) {
    if (value) static_cast<SelfhostScope*>(frame)->temporaries.push_back(value);
}

void csec_selfhost_range_track(void* frame, void* value) {
    if (value) static_cast<SelfhostScope*>(frame)->ranges.push_back(value);
}

void** csec_selfhost_scope_slot(void* frame, int ordinal) {
    return &static_cast<SelfhostScope*>(frame)->slots[ordinal];
}

void csec_selfhost_scope_store(void** slot, void* value) {
    csec_rc_retain(value);
    csec_rc_release(*slot);
    *slot = value;
}

void csec_selfhost_scope_collect(void* frame) {
    auto& temporaries = static_cast<SelfhostScope*>(frame)->temporaries;
    for (auto* value : temporaries) csec_rc_release(value);
    temporaries.clear();
}

void csec_selfhost_scope_end(void* frame, void* result) {
    auto* scope = static_cast<SelfhostScope*>(frame);
    csec_rc_retain(result);
    csec_selfhost_scope_collect(frame);
    for (const auto& slot : scope->slots) csec_rc_release(slot.second);
    for (void* range : scope->ranges) {
        if (range != result) csecFree(static_cast<long long*>(range) - 2);
    }
    delete scope;
}
