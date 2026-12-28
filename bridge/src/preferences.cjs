const { createElement: h } = require("react");
const { preferenceData } = require("./state.cjs");
const { revoke, tokenStore } = require("./tokens.cjs");

function configure(context, api) {
  const { Form, ActionPanel, Action, useNavigation } = api;
  const { fields, save } = preferenceData(context);
  const controls = {
    textfield: Form.TextField, textarea: Form.TextArea, checkbox: Form.Checkbox,
    dropdown: Form.Dropdown, file: Form.TextField, directory: Form.TextField,
  };
  const editable = fields.filter(({ type, secret }) => secret || Object.hasOwn(controls, type ?? "textfield"));
  return function Preferences() {
    const { pop } = useNavigation();
    async function submit(values) {
      try {
        save(values);
      } catch (error) {
        return api.showToast({ style: api.Toast.Style.Failure, title: error.message });
      }
      if (context.resume) return process.send({ topic: "resume" });
      await api.showHUD("Preferences saved");
      pop();
    }
    const tokens = tokenStore(context.remember ? context.folder : undefined);
    const logouts = tokens.entries().map(([id, token]) => h(Action, {
      key: id, title: `Log Out of ${token.providerName ?? id}`, icon: "raycast://icons/Logout", style: Action.Style.Destructive,
      async onAction() {
        tokens.delete(id);
        revoke(token).catch(() => {});
        await api.showHUD(`Logged out of ${token.providerName ?? id}`);
        pop();
      },
    }));
    if (!fields.length) {
      return h(api.Detail, { markdown: "No preferences for this command.", actions: logouts.length && h(ActionPanel, null, logouts) });
    }
    const action = (editable.length || logouts.length) && h(ActionPanel, null,
      editable.length ? h(Action.SubmitForm, { title: context.resume ? "Save and Continue" : "Save Preferences", onSubmit: submit }) : null, logouts);
    const rows = editable.map((field) => {
      const { id, title, name, type, scope, placeholder, description, label, value, required, secret } = field;
      const control = secret ? Form.PasswordField : controls[type ?? "textfield"];
      const options = field.data?.map(({ title, value }) => h(Form.Dropdown.Item, { key: value, title, value }));
      const caption = title || label || name;
      return h(control, {
        key: id, id, title: scope === "command" ? `${caption} · Command` : caption,
        placeholder, label, info: description, required,
        ...(secret ? { saved: Boolean(value) } : { defaultValue: value }),
      }, options);
    });
    if (context.resume) {
      rows.unshift(h(Form.Description, { key: "setup", text: `${context.command.title ?? context.command.name} needs a few settings before it can run.` }));
    }
    if (editable.length !== fields.length) {
      rows.push(h(Form.Description, { key: "unsupported", text: "Some preferences of this extension can’t be edited here." }));
    }
    return h(Form, { navigationTitle: "Preferences", actions: action }, rows);
  };
}

module.exports = { configure };
