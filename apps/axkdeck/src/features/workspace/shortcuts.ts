function isEditableTarget(target: EventTarget | null): boolean {
    if (!(target instanceof Element)) return false;
    if (target.closest('input, textarea, select')) return true;
    if (target instanceof HTMLElement && typeof target.isContentEditable === 'boolean') {
        return target.isContentEditable;
    }
    const editableAncestor = target.closest('[contenteditable]');
    if (!editableAncestor) return false;
    const value = editableAncestor.getAttribute('contenteditable')?.toLowerCase();
    return value === '' || value === 'true' || value === 'plaintext-only';
}

export function hasOpenFloatingOverlay(root: ParentNode = document): boolean {
    return Boolean(root.querySelector('.select-popup, .editor-select-popup, .dialog-autocomplete-list, [role="menu"]'));
}

export function isSettingsShortcut(event: KeyboardEvent): boolean {
    return (
        !event.defaultPrevented &&
        !event.repeat &&
        !event.altKey &&
        !event.shiftKey &&
        event.key === ',' &&
        (event.ctrlKey || event.metaKey) &&
        !isEditableTarget(event.target)
    );
}
