// Installed-header smoke test. Match the ownership order of a node.
#include <memory>
#include <snos_sdk.h>

template <typename T, void (*release)(T *)>
using Owner = std::unique_ptr<T, decltype(release)>;

int main() {
    CvmEngine *raw = nullptr;
    if (cvm_engine_create(CVM_ABI_VERSION, 0, &raw)) return 1;
    Owner<CvmEngine, cvm_engine_destroy> engine(raw, cvm_engine_destroy);
    Owner<SnosRegistry, snos_registry_free> registry(
        snos_registry_new(engine.get(), BF_CHAINED_OS), snos_registry_free);
    Owner<BfSession, bf_session_destroy> session(
        bf_session_create(engine.get()), bf_session_destroy);
    if (!registry || !session) return 1;
    // Unbound registries and incomplete plans must fail before execution.
    SnosState state{};
    if (snos_registry_state(registry.get(), session.get(), 1, &state) != CVM_OPERAND) return 1;
    SnosDispatch *d = nullptr;
    if (snos_dispatch_new(nullptr, &d) != CVM_OPERAND || d) return 1;
    snos_snapshot_free(nullptr);
    snos_chain_free(nullptr);
    snos_access_free(nullptr);
    snos_output_free(nullptr);
    snos_index_free(nullptr);
    snos_bundle_free(nullptr);
    return 0;
}
