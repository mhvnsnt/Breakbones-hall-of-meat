#pragma once
#include <memory>
namespace amr {
// Ops logs every invoked rc, including a FAIL row for every negative result.
// A failed wait does not prove termination: deliberately retain the argument
// and handle until process exit. The caller fails closed before other workers.
template<class Probe, class Ops>
bool run_native_probe(std::unique_ptr<Probe> probe, Ops& ops) {
    const int thread = ops.create();
    ops.result("create", thread);
    if (thread < 0) return false;
    auto* pointer = probe.get();
    const int start = ops.start(thread, &pointer);
    ops.result("start", start);
    if (start < 0) {
        ops.result("delete", ops.remove(thread));
        return false; // never started, so argument can be destroyed
    }
    const int wait = ops.wait(thread);
    ops.result("wait", wait);
    if (wait < 0) {
        (void)probe.release(); // worker may still own it; never delete a live thread
        return false;
    }
    const int removed = ops.remove(thread);
    ops.result("delete", removed);
    return removed >= 0 && ops.isolated(*probe);
}
} // namespace amr
