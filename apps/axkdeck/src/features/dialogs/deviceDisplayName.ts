export function formatDeviceDisplayName(model: string, serial?: string, targetLabel?: string): string {
    const cleanModel = model.trim() || 'USB device';
    const cleanSerial = serial?.trim() ?? '';
    const cleanTarget = targetLabel?.trim() ?? '';
    const base = cleanSerial ? `${cleanModel} (${cleanSerial})` : cleanModel;
    if (!cleanTarget || cleanTarget === cleanModel || cleanTarget === base) return base;
    return `${base} · ${cleanTarget}`;
}
