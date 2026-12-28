const Reconciler = require("react-reconciler");
const { ConcurrentRoot, DefaultEventPriority, NoEventPriority } = require("react-reconciler/constants");

let priority = NoEventPriority;
const noop = () => {};
const no = () => false;
const renderer = Reconciler({
  isPrimaryRenderer: true,
  supportsPersistence: true,
  getRootHostContext: () => ({}),
  getChildHostContext: (context) => context,
  getPublicInstance: (node) => node,
  getCurrentUpdatePriority: () => priority,
  setCurrentUpdatePriority: (value) => { priority = value; },
  resolveUpdatePriority: () => priority || DefaultEventPriority,
  scheduleTimeout: setTimeout,
  cancelTimeout: clearTimeout,
  noTimeout: -1,
  supportsMicrotasks: true,
  scheduleMicrotask: queueMicrotask,
  maySuspendCommit: no,
  maySuspendCommitOnUpdate: no,
  maySuspendCommitInSyncRender: no,
  shouldAttemptEagerTransition: no,
  prepareForCommit: () => null,
  resetAfterCommit: (container) => container.update(),
  createInstance: (type, props) => ({ type, props, children: [] }),
  createTextInstance: (text) => ({ type: "text", props: { text }, children: [] }),
  shouldSetTextContent: no,
  appendInitialChild: (node, child) => node.children.push(child),
  finalizeInitialChildren: no,
  detachDeletedInstance: noop,
  cloneInstance: (node, type, oldProps, props, keep) => ({
    type, props, children: keep ? node.children : [],
  }),
  cloneHiddenInstance: () => ({ type: "hidden", children: [] }),
  cloneHiddenTextInstance: () => ({ type: "hidden", children: [] }),
  createContainerChildSet: () => [],
  appendChildToContainerChildSet: (children, child) => children.push(child),
  finalizeContainerChildren: noop,
  replaceContainerChildren: (container, children) => { container.children = children; },
});

function mount(screen, element, onError) {
  const root = renderer.createContainer(screen, ConcurrentRoot, null, false, null, "", onError, noop, noop, noop);
  function render(next) {
    renderer.updateContainerSync(next, root);
    renderer.flushSyncWork();
  }
  render(element);
  return () => render(null);
}

module.exports = { mount, flush: renderer.flushSyncFromReconciler };
