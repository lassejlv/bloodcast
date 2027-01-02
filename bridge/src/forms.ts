import { createElement as h, type ReactNode, useEffect, useImperativeHandle, useState } from "react";
import type { Markup } from "./markup.ts";
import type { Node, Props, Value } from "./nodes.ts";

/** Opens another page on top of the current one, and goes back. */
export interface Navigation {
  readonly push: (page: ReactNode, input?: unknown, onPop?: () => unknown) => void;
  readonly pop: () => void;
}
export type Notify = (text: string) => void;
type Accept = (value: Value) => void;

const dots = "••••••••";

/** What fields with `storeValue` had when their form was last submitted, by id. */
export interface FieldMemory {
  readonly recall: (id: string) => Value;
  readonly keep: (values: Props) => void;
}

/** Field values as JSON, where a date would come back as text. */
export const pack = (values: Props): Props => Object.fromEntries(Object.entries(values).map(([id, value]) =>
  [id, value instanceof Date ? { date: value.toISOString() } : value]));
export const unpack = (value: Value): Value => typeof value?.date === "string" ? new Date(value.date) : value;

function field(kind: string, memory: FieldMemory) {
  return function Field({ ref, value, defaultValue, onChange, ...props }: Props) {
    const [stored] = useState<Value>(() => props.storeValue && kind !== "password" && value === undefined ? memory.recall(props.id) : undefined);
    const [draft, setDraft] = useState<Value>(stored ?? defaultValue);
    const [focused, setFocused] = useState(0);
    function commit(next: Value) {
      setDraft(next);
      onChange?.(next);
    }
    useEffect(() => { if (stored !== undefined) onChange?.(stored); }, []);
    useImperativeHandle(ref, () => ({ focus: () => setFocused((count) => count + 1), reset: () => commit(defaultValue) }));
    return h("field", {
      ...props, kind, value: value === undefined ? draft : value, commit, focused,
      // A stored choice may not be there anymore.
      ...(stored !== undefined && draft === stored && { fallback: defaultValue }),
    });
  };
}

export function createForm(memory: FieldMemory) {
  const date = field("date", memory);
  return Object.assign((props: Props) => h("form", props, props.children, props.actions), {
    TextField: field("text", memory), TextArea: field("area", memory), PasswordField: field("password", memory),
    Checkbox: field("check", memory), FilePicker: field("files", memory),
    DatePicker: Object.assign(date, {
      Type: { Date: "date", DateTime: "date_time" },
      isFullDay: (date: Date) => !(date.getHours() || date.getMinutes() || date.getSeconds()),
    }),
    Dropdown: Object.assign(field("choice", memory), { Item: "option", Section: "group" }),
    TagPicker: Object.assign(field("tags", memory), { Item: "option", Section: "group" }),
    Description: "description", Separator: "separator",
    LinkAccessory: "link",
    DropdownItem: "option", DropdownSection: "group", TagPickerItem: "option",
  });
}

export function SubmitForm({ title = "Submit Form", icon = "raycast://icons/Checkmark", ...props }: Props) {
  return h("action", { ...props, title, icon });
}

/** The choices of a dropdown or tag picker, also the ones in sections. */
export function options(node: Pick<Node, "children">): Props[] {
  return node.children.flatMap((child) => child.type === "option" ? [child.props] : options(child));
}

function initialValue(props: Props, choices: ReadonlyArray<Props>): Value {
  const { kind } = props;
  const gone = kind === "choice" && "fallback" in props && choices.length > 0 && !choices.some((choice) => choice.value === props.value);
  const value = gone ? props.fallback : props.value;
  if (value !== undefined && value !== null) return value;
  switch (kind) {
    case "check": return false;
    case "date": return null;
    case "files":
    case "tags": return [];
    case "choice": return choices[0]?.value ?? "";
    default: return "";
  }
}

// A saved password stays out of the form. Leaving the field alone keeps it, and emptying it removes it.
function keepsSaved({ saved, value }: Props): boolean {
  return Boolean(saved && value === undefined);
}

function format(value: Value, props: Props): string {
  if (value instanceof Date) return value.toISOString().slice(0, props.type === "date" ? 10 : undefined);
  if (Array.isArray(value)) return value.join("\n");
  return String(value ?? "");
}

function editRow(title: string, subtitle: string, onAction: () => void, actionTitle = "Apply") {
  return h("item", { key: title, title, subtitle }, h("action", { title: actionTitle, onAction }));
}

interface EditorProps {
  readonly props: Props;
  readonly title: string;
  readonly value: Value;
  readonly accept: Accept;
  readonly notify: Notify;
}

function Editor({ props, title, value, accept, notify }: EditorProps) {
  const secret = props.kind === "password";
  const [draft, setDraft] = useState(secret ? "" : format(value, props));
  const apply = () => {
    let next: Value = draft;
    if (props.kind === "files") next = draft.split("\n").filter(Boolean);
    if (props.kind === "date") {
      next = draft ? new Date(draft) : null;
      if (next && (!Number.isFinite(next.getTime()) || next < props.min || next > props.max)) {
        return notify("Enter a valid date within the allowed range.");
      }
    }
    accept(next);
  };
  return h("list", {
    filtering: false, secret, navigationTitle: title, searchBarPlaceholder: props.placeholder || title, onSearchTextChange: setDraft,
  }, editRow(`Apply ${title}`, draft && secret ? dots : draft || "Empty", apply));
}

interface PickerProps {
  readonly props: Props;
  readonly title: string;
  readonly choices: ReadonlyArray<Props>;
  readonly value: Value;
  readonly accept: Accept;
}

function Picker({ props, title, choices, value, accept }: PickerProps) {
  const multiple = props.kind === "tags";
  const [selected, setSelected] = useState<Value[]>(multiple ? value : [value]);
  return h("list", { navigationTitle: title, searchBarPlaceholder: title, onSearchTextChange: props.onSearchTextChange },
    multiple && editRow("Apply Selection", `${selected.length} selected`, () => accept(selected)),
    choices.map((choice) => {
      const checked = selected.includes(choice.value);
      return editRow(choice.title, checked ? "Selected" : "", () => {
        if (!multiple) return accept(choice.value);
        setSelected(checked ? selected.filter((v) => v !== choice.value) : [...selected, choice.value]);
      }, multiple ? "Toggle" : "Select");
    }));
}

/** The action that opens a dropdown beside the search field, for systems that draw plain rows. */
export function accessoryAction(node: Node, { push, pop }: Navigation) {
  const { props } = node;
  const title = props.tooltip || props.placeholder || "Filter";
  const choices = options(node);
  const value = props.value ?? props.defaultValue ?? choices[0]?.value;
  const accept: Accept = (next) => {
    pop();
    props.onChange?.(next);
  };
  return { title, onAction: () => push(h(Picker, { props, title, choices, value, accept })) };
}

/** The fields of a form, for systems with native controls. */
export function formView(root: Node, markup: Markup, revisions: Readonly<Record<string, unknown>>) {
  return root.children.filter(({ type }) => type !== "panel").map(({ type, props, children }) => {
    if (type !== "field") return { kind: type, title: props.title, text: props.text };
    const { id, kind, title, info, error } = props;
    const node = { children };
    const choices = options(node);
    const value = initialValue(props, choices);
    return {
      id, kind, title, info, error, revision: revisions[id], label: props.label,
      ...(kind === "password" ? { filled: Boolean(value || keepsSaved(props)) } : { value }),
      placeholder: props.placeholder, focus: props.autoFocus, focused: props.focused || undefined, type: props.type, min: props.min, max: props.max,
      multiple: props.allowMultipleSelection ?? true, files: props.canChooseFiles ?? true,
      folders: props.canChooseDirectories ?? false, hidden: props.showHiddenFiles ?? false,
      options: choices.length ? choices.map(({ title, value, icon }) => ({ title, value, image: markup.image(icon) })) : undefined,
    };
  });
}

/** What happened to a native control. */
export interface FieldChange {
  readonly id: string;
  readonly event?: string | undefined;
  readonly value?: Value;
}

export function changeField(root: Node | undefined, { id, event, value }: FieldChange): void {
  const node = root?.children.find(({ type, props }) => type === "field" && props.id === id);
  if (!node) return;
  const { kind, min, max, commit, onBlur, onFocus } = node.props;
  const present = initialValue(node.props, options(node));
  if (event === "focus") return onFocus?.({ type: "focus", target: { id, value: present } });
  if (event === "blur") return onBlur?.({ type: "blur", target: { id, value: present } });
  if (kind === "date") {
    const date = value ? new Date(value) : null;
    if (date && (!Number.isFinite(date.getTime()) || date < min || date > max)) return;
    return commit(date);
  }
  if (kind === "check") return commit(Boolean(value));
  if (kind === "tags" || kind === "files") return commit(Array.isArray(value) ? value.map(String) : []);
  commit(String(value ?? ""));
}

type AddRow = (id: string, title: string, subtitle: string, icon: string, actions: ReadonlyArray<Props>) => void;

/** What a form has to remember, by field id. Passwords are never among it, because it's kept as plain text. */
export function fieldValues(root: Node, matches: (props: Props) => unknown = () => true): Props {
  return Object.fromEntries(root.children.flatMap((node) => {
    const { type, props } = node;
    if (type !== "field" || props.kind === "password" || !matches(props)) return [];
    return [[props.id, initialValue(props, options(node))]];
  }));
}

/** What a form does around the `onSubmit` of an extension. */
export interface Submission {
  /** The values are on their way to the extension, which may close the form before it returns. */
  readonly submitting: (root: Node) => void;
  /** The extension sent the person back to the form. */
  readonly refused: (root: Node) => void;
}

/** Adds a row for every field and action of a form, and returns its descriptions. */
export function formRows(
  root: Node, actions: ReadonlyArray<Props>, add: AddRow,
  { push, pop, notify, submitting, refused }: Navigation & Submission & { readonly notify: Notify },
): string {
  const fields = root.children.filter((child) => child.type === "field");
  const values: Record<string, Value> = Object.create(null);
  let problem = "";
  for (const node of fields) {
    const props = node.props;
    const { id, kind, label, onBlur, onFocus, commit } = props;
    const title = props.title || label || id;
    const choices = options(node);
    const value = initialValue(props, choices);
    values[id] = keepsSaved(props) ? undefined : value;
    if (props.error) problem ||= `${title}: ${props.error}`;
    if (props.required && !keepsSaved(props) && (value == null || value === "" || value.length === 0)) problem ||= `${title} is required.`;
    const event = (type: string, value: Value) => ({ type, target: { id, value } });
    const edit = () => {
      onFocus?.(event("focus", value));
      const accept: Accept = (next) => {
        if (kind !== "check") pop();
        commit(next);
        onBlur?.(event("blur", next));
      };
      if (kind === "check") return accept(!value);
      const picker = kind === "choice" || kind === "tags";
      push(picker ? h(Picker, { props, title, value, choices, accept }) : h(Editor, { props, title, value, accept, notify }),
        picker || kind === "password" ? "" : format(value, props));
    };
    let subtitle = kind === "password" ? (value || keepsSaved(props) ? dots : "") : format(value, props);
    if (kind === "check") subtitle = [label !== title && label, value ? "On" : "Off"].filter(Boolean).join(" · ");
    if (kind === "choice" || kind === "tags") {
      const selected: Value[] = kind === "choice" ? [value] : value;
      subtitle = selected.map((v) => choices.find((item) => item.value === v)?.title ?? v).join(", ");
    }
    add(id, title, props.error || subtitle || props.placeholder || props.info || "Not set", "", [
      { title: kind === "check" ? "Toggle" : "Edit", onAction: edit },
    ]);
  }
  actions.forEach((action, index) => {
    const onAction = action.onSubmit ? async () => {
      if (problem) return notify(problem);
      submitting(root);
      if (await action.onSubmit({ ...values }) !== false) return;
      refused(root);
      notify("Check the highlighted fields.");
    } : action.onAction;
    add(`form-action-${index}`, action.title, "", "", [{ title: action.title, onAction, submenu: action.submenu }]);
  });
  return root.children.filter((child) => child.type === "description")
    .map(({ props }) => [props.title, props.text].filter(Boolean).join(": ")).join("\n\n");
}
