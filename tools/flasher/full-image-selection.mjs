export function createFullImageSelectionState() {
  return { selected: '', file: null, request: 0 };
}

export function beginFullImageSelection(state, name) {
  state.request += 1;
  state.selected = name;
  state.file = null;
  return state.request;
}

export function commitFullImageSelection(state, request, name, data) {
  if (!isCurrentFullImageSelection(state, request, name)) return false;
  state.file = { name, size: data.length, data };
  return true;
}

export function isCurrentFullImageSelection(state, request, name) {
  return state.request === request && state.selected === name;
}

export function reconcileFullImageSelection(state, records) {
  if (!state.selected) return false;
  const stillAvailable = records.some((record) => (
    record.type === 'full' && record.name === state.selected
  ));
  if (stillAvailable) return false;
  beginFullImageSelection(state, '');
  return true;
}
