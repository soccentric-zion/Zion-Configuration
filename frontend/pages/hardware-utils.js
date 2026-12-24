// Shared helper for manifest-driven hardware pages.

export function peripheralsOf(data, kind) {
    return (data.manifest || []).filter(peripheral => peripheral.kind === kind);
}
