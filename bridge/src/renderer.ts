import type { ReactNode } from "react";
import Reconciler from "react-reconciler";
import { ConcurrentRoot, DefaultEventPriority, NoEventPriority } from "react-reconciler/constants.js";
import type { Container, Node, Props } from "./nodes.ts";

let priority: number = NoEventPriority;
const noop = () => {};
const no = () => false;
const hidden = (): Node => ({ type: "hidden", props: {}, children: [] });
type Config = Reconciler.HostConfig<
  string, Props, Container, Node, Node, never, never, never, never, Node, object, Node[], ReturnType<typeof setTimeout>, number, null,
  null, never, never, never, never
>;
const config: Partial<Config> = {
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
  appendInitialChild: (node, child) => { node.children.push(child); },
  finalizeInitialChildren: no,
  detachDeletedInstance: noop,
  cloneInstance: (node, type, _oldProps, props, keep) => ({ type, props, children: keep ? node.children : [] }),
  cloneHiddenInstance: hidden,
  cloneHiddenTextInstance: hidden,
  createContainerChildSet: () => [],
  appendChildToContainerChildSet: (children, child) => { children.push(child); },
  finalizeContainerChildren: noop,
  replaceContainerChildren: (container, children) => { container.children = children; },
};
// The types ask for every feature React DOM has, such as view transitions. React only calls what a renderer uses.
const renderer = Reconciler(config as Config);

/** Draws an element, and returns how to remove it. */
export function mount(screen: Container, element: ReactNode, onError: (error: unknown) => void): () => void {
  const root = renderer.createContainer(screen, ConcurrentRoot, null, false, null, "", onError, noop, noop, noop, null);
  function render(next: ReactNode) {
    renderer.updateContainerSync(next, root);
    renderer.flushSyncWork();
  }
  render(element);
  return () => render(null);
}

/** Runs an extension's callback and draws what it changed before returning. */
export const flush: <A>(run: () => A) => A = renderer.flushSyncFromReconciler;
