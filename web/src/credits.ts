/** The credits dialog: opened from the settings panel, closed by its button, Escape or a click on the backdrop. */
export interface CreditsElements {
    dialog: HTMLDialogElement;
    openButton: HTMLButtonElement;
}

/** Whether a click landed on the dialog's own backdrop (outside its box) rather than inside the content. */
export function isBackdropClick(
    point: { clientX: number; clientY: number },
    rect: { left: number; right: number; top: number; bottom: number },
): boolean {
    return (
        point.clientX < rect.left ||
        point.clientX > rect.right ||
        point.clientY < rect.top ||
        point.clientY > rect.bottom
    );
}

export function initCredits({ dialog, openButton }: CreditsElements): void {
    openButton.addEventListener('click', () => {
        if (!dialog.open) {
            dialog.showModal();
        }
    });
    dialog.addEventListener('click', (event) => {
        // A click inside the dialog reports a point inside its rect; the ::backdrop reports the dialog itself.
        if (event.target === dialog && isBackdropClick(event, dialog.getBoundingClientRect())) {
            dialog.close();
        }
    });
    dialog.addEventListener('close', () => {
        openButton.focus();
    });
}
