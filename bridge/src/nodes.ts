/**
 * Anything an extension passes to a component. Extensions are bundled without type checks, so this is the one place
 * that says `any`. Code that reads such a value converts it before it's sent to the app.
 */
export type Value = any;
export type Props = Readonly<Record<string, Value>>;

/** An element of a page after React has drawn it. */
export interface Node {
  readonly type: string;
  readonly props: Props;
  children: Node[];
}

/** A root that React draws into. */
export interface Container {
  children: Node[];
  /** React changed something. */
  readonly update: () => void;
}
