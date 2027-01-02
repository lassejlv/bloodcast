import { type ComponentType, createElement as h } from "react";
import * as Effect from "effect/Effect";
import type { Boundary } from "./boundary.ts";
import type { Files } from "./files.ts";
import type { Keyring } from "./keyring.ts";
import type { Network } from "./network.ts";
import type { Value } from "./nodes.ts";
import { type SettingsContext, preferenceData } from "./state.ts";
import { type Token, revoke, tokenStore } from "./tokens.ts";
import type { Views } from "./views.ts";

/** What the settings page uses of the API. */
export interface PreferencesApi extends Pick<Views["components"], "Form" | "ActionPanel" | "Action" | "Detail" | "useNavigation"> {
  readonly say: (text: string) => void;
  /** Shows why saving failed. */
  readonly showFailure: (message: string) => Promise<unknown>;
  /** Asks the questions again that the person didn't want to see anymore, when there are any. */
  readonly forgetAnswers?: (() => void) | undefined;
  /** Starts the command that was waiting for its settings. */
  readonly resume?: (() => void) | undefined;
}

/** The settings page of a command. It reads the manifest, and never runs the extension. */
export const configure = Effect.fn("Preferences.make")(function* (
  context: SettingsContext, api: PreferencesApi, boundary: Boundary<Files | Keyring | Network>,
) {
  const { Form, ActionPanel, Action, Detail, useNavigation, resume, forgetAnswers } = api;
  const { fields, save } = yield* preferenceData(context);
  const tokens = yield* tokenStore(context.remember ? context.folder : undefined);
  const controls: Readonly<Record<string, ComponentType<Value>>> = {
    textfield: Form.TextField, textarea: Form.TextArea, checkbox: Form.Checkbox,
    dropdown: Form.Dropdown, file: Form.TextField, directory: Form.TextField,
  };
  const controlOf = (type = "textfield") => Object.hasOwn(controls, type) ? controls[type] : undefined;

  return function Preferences() {
    const { pop } = useNavigation();
    async function submit(values: Record<string, unknown>) {
      try {
        await boundary.promise(save(values));
      } catch (error) {
        return api.showFailure(error instanceof Error ? error.message : String(error));
      }
      if (resume) return resume();
      api.say("Preferences saved");
      pop();
      return undefined;
    }
    async function logOut(id: string, token: Token, name: string) {
      await boundary.promise(tokens.remove(id));
      boundary.start(revoke(token));
      api.say(`Logged out of ${name}`);
      pop();
    }
    const logouts = tokens.entries().map(([id, token]) => {
      const name = String(token.providerName ?? id);
      return h(Action, {
        key: id, title: `Log Out of ${name}`, icon: "raycast://icons/Logout", style: Action.Style.Destructive,
        onAction: () => logOut(id, token, name),
      });
    });
    const extras = [...logouts, ...(forgetAnswers ? [h(Action, {
      key: "$answers", title: "Reset Confirmation Dialogs", icon: "raycast://icons/ArrowCounterClockwise",
      onAction: () => {
        forgetAnswers();
        api.say("Confirmation dialogs are back");
        pop();
      },
    })] : [])];
    if (!fields.length) {
      return h(Detail, { markdown: "No preferences for this command.", actions: extras.length && h(ActionPanel, null, extras) });
    }
    const rows = fields.flatMap((field) => {
      const { id, title, name, scope, placeholder, description, label, value, required, secret } = field;
      const control = secret ? Form.PasswordField : controlOf(field.type);
      if (!control) return [];
      const options = field.data?.map(({ title, value }) => h(Form.Dropdown.Item, { key: String(value), title, value }));
      const caption = title || label || name;
      return [h(control, {
        key: id, id, title: scope === "command" ? `${caption} · Command` : caption,
        placeholder, label, info: description, required,
        ...(secret ? { saved: Boolean(value) } : { defaultValue: value }),
      }, options)];
    });
    const editable = rows.length;
    const action = (editable || extras.length) && h(ActionPanel, null,
      editable ? h(Action.SubmitForm, { title: resume ? "Save and Continue" : "Save Preferences", onSubmit: submit }) : null, extras);
    if (resume) {
      rows.unshift(h(Form.Description, { key: "setup", text: `${context.command.title ?? context.command.name} needs a few settings before it can run.` }));
    }
    if (editable !== fields.length) {
      rows.push(h(Form.Description, { key: "unsupported", text: "Some preferences of this extension can’t be edited here." }));
    }
    return h(Form, { navigationTitle: "Preferences", actions: action }, rows);
  };
});
