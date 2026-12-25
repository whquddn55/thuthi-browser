// Keyboard helpers for Input.dispatchKeyEvent.
// Modifiers bitmask (CDP): Alt=1, Control=2, Meta=4, Shift=8

const KEYS = {
  Enter: { code: 'Enter', keyCode: 13, text: '\r' },
  Tab: { code: 'Tab', keyCode: 9 },
  Escape: { code: 'Escape', keyCode: 27 },
  Backspace: { code: 'Backspace', keyCode: 8 },
  Delete: { code: 'Delete', keyCode: 46 },
  Space: { code: 'Space', keyCode: 32, key: ' ', text: ' ' },
  ArrowUp: { code: 'ArrowUp', keyCode: 38 },
  ArrowDown: { code: 'ArrowDown', keyCode: 40 },
  ArrowLeft: { code: 'ArrowLeft', keyCode: 37 },
  ArrowRight: { code: 'ArrowRight', keyCode: 39 },
  Home: { code: 'Home', keyCode: 36 },
  End: { code: 'End', keyCode: 35 },
  PageUp: { code: 'PageUp', keyCode: 33 },
  PageDown: { code: 'PageDown', keyCode: 34 },
  F1: { code: 'F1', keyCode: 112 }, F2: { code: 'F2', keyCode: 113 }, F3: { code: 'F3', keyCode: 114 }, F4: { code: 'F4', keyCode: 115 },
  F5: { code: 'F5', keyCode: 116 }, F6: { code: 'F6', keyCode: 117 }, F7: { code: 'F7', keyCode: 118 }, F8: { code: 'F8', keyCode: 119 },
  F9: { code: 'F9', keyCode: 120 }, F10: { code: 'F10', keyCode: 121 }, F11: { code: 'F11', keyCode: 122 }, F12: { code: 'F12', keyCode: 123 },
  // Modifiers are also keys in their own right: keyboard.down('Shift') holds Shift.
  Shift: { code: 'ShiftLeft', keyCode: 16, self: 8 },
  Control: { code: 'ControlLeft', keyCode: 17, self: 2 },
  Alt: { code: 'AltLeft', keyCode: 18, self: 1 },
  Meta: { code: 'MetaLeft', keyCode: 91, self: 4 },
  Command: { code: 'MetaLeft', keyCode: 91, key: 'Meta', self: 4 },
  ControlOrMeta: { code: 'ControlLeft', keyCode: 17, key: 'Control', self: 2, mac: { code: 'MetaLeft', keyCode: 91, key: 'Meta', self: 4 } },
};

const MOD = { Alt: 1, Control: 2, Ctrl: 2, Meta: 4, Command: 4, Cmd: 4, Shift: 8 };

// On macOS the browser does not turn Cmd+key into editing actions by itself when the event
// arrives over CDP; the matching editing command has to be passed explicitly.
const MAC_EDITING = {
  'Meta+a': ['selectAll'], 'Meta+c': ['copy'], 'Meta+v': ['paste'], 'Meta+x': ['cut'], 'Meta+z': ['undo'], 'Meta+Shift+z': ['redo'],
  'Meta+ArrowLeft': ['moveToBeginningOfLine'], 'Meta+ArrowRight': ['moveToEndOfLine'],
  'Meta+Shift+ArrowLeft': ['moveToBeginningOfLineAndModifySelection'], 'Meta+Shift+ArrowRight': ['moveToEndOfLineAndModifySelection'],
  'Meta+ArrowUp': ['moveToBeginningOfDocument'], 'Meta+ArrowDown': ['moveToEndOfDocument'],
  'Meta+Backspace': ['deleteToBeginningOfLine'], 'Alt+Backspace': ['deleteWordBackward'], 'Alt+Delete': ['deleteWordForward'],
  'Alt+ArrowLeft': ['moveWordLeft'], 'Alt+ArrowRight': ['moveWordRight'],
  'Alt+Shift+ArrowLeft': ['moveWordLeftAndModifySelection'], 'Alt+Shift+ArrowRight': ['moveWordRightAndModifySelection'],
};

/** "ControlOrMeta+a" → { key, code, keyCode, text, modifiers, commands } */
export function parseKey(combo, platform = process.platform) {
  const k = parseKeyInner(combo, platform);
  if (platform === 'darwin') {
    const names = [];
    if (k.modifiers & MOD.Meta) names.push('Meta');
    if (k.modifiers & MOD.Alt) names.push('Alt');
    if (k.modifiers & MOD.Shift) names.push('Shift');
    const sig = [...names, k.key.length === 1 ? k.key.toLowerCase() : k.key].join('+');
    if (MAC_EDITING[sig]) k.commands = MAC_EDITING[sig];
  }
  return k;
}

function parseKeyInner(combo, platform) {
  const parts = combo.split('+').map((p) => p.trim()).filter(Boolean);
  const keyPart = parts.pop();
  let modifiers = 0;
  for (const m of parts) {
    if (m === 'ControlOrMeta') modifiers |= platform === 'darwin' ? MOD.Meta : MOD.Control;
    else if (MOD[m] !== undefined) modifiers |= MOD[m];
    else throw new Error(`unknown modifier ${m}`);
  }
  if (KEYS[keyPart]) {
    const k = platform === 'darwin' && KEYS[keyPart].mac ? { ...KEYS[keyPart], ...KEYS[keyPart].mac } : KEYS[keyPart];
    // Holding a modifier reports itself as held, which is what the page expects.
    if (k.self) modifiers |= k.self;
    return { key: k.key || keyPart, code: k.code, keyCode: k.keyCode, text: k.text, modifiers };
  }
  if (keyPart.length === 1) {
    const ch = keyPart;
    const upper = ch.toUpperCase();
    const isLetter = /[a-z]/i.test(ch);
    const isDigit = /[0-9]/.test(ch);
    const code = isLetter ? `Key${upper}` : isDigit ? `Digit${ch}` : undefined;
    const keyCode = isLetter || isDigit ? upper.charCodeAt(0) : ch.charCodeAt(0);
    // with Control/Meta held, no text is inserted
    const text = modifiers & (MOD.Control | MOD.Meta) ? undefined : ch;
    return { key: modifiers & MOD.Shift && isLetter ? upper : ch, code, keyCode, text, modifiers };
  }
  throw new Error(`unknown key ${keyPart}`);
}
