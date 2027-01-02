import { randomUUID } from "node:crypto";
import { useState } from "react";
import type { Value } from "./nodes.ts";

// What Raycast called things in its first versions. Its package still has these, so extensions can still use them.

const moved: Readonly<Record<string, string>> = {
  ActionPanelItem: "Action", ActionPanelSection: "ActionPanel.Section", ActionPanelSubmenu: "ActionPanel.Submenu",
  CopyToClipboardAction: "Action.CopyToClipboard", OpenAction: "Action.Open", OpenInBrowserAction: "Action.OpenInBrowser",
  OpenWithAction: "Action.OpenWith", PasteAction: "Action.Paste", PushAction: "Action.Push",
  ShowInFinderAction: "Action.ShowInFinder", SubmitFormAction: "Action.SubmitForm", TrashAction: "Action.Trash",
  ListItem: "List.Item", ListSection: "List.Section",
  FormCheckbox: "Form.Checkbox", FormDatePicker: "Form.DatePicker", FormDropdown: "Form.Dropdown",
  FormDropdownItem: "Form.Dropdown.Item", FormDropdownSection: "Form.Dropdown.Section", FormSeparator: "Form.Separator",
  FormTagPicker: "Form.TagPicker", FormTagPickerItem: "Form.TagPicker.Item", FormTextArea: "Form.TextArea", FormTextField: "Form.TextField",
  AlertActionStyle: "Alert.ActionStyle", ImageMask: "Image.Mask", ToastStyle: "Toast.Style",
  copyTextToClipboard: "Clipboard.copy", pasteText: "Clipboard.paste", clearClipboard: "Clipboard.clear", readTextFromClipboard: "Clipboard.readText",
  allLocalStorageItems: "LocalStorage.allItems", clearLocalStorage: "LocalStorage.clear", getLocalStorageItem: "LocalStorage.getItem",
  removeLocalStorageItem: "LocalStorage.removeItem", setLocalStorageItem: "LocalStorage.setItem",
  unstable_AI: "AI",
};

/** The old names of everything in the API. A command without a page has no components, and no old names for them either. */
export function oldNames(api: Readonly<Record<string, Value>>, render: (element: Value) => void): Record<string, unknown> {
  const names: Record<string, unknown> = {
    render,
    randomId: () => randomUUID(),
    useId: () => useState(() => randomUUID())[0],
    useUnstableAI: () => undefined,
    // Nothing has to tell a panel to update since React does.
    useActionPanel: () => ({ update() {} }),
  };
  for (const [old, now] of Object.entries(moved)) {
    const value = now.split(".").reduce((found: Value, key) => found?.[key], api);
    if (value !== undefined) names[old] = value;
  }
  // These were read as `preferences.name.value`.
  Object.defineProperty(names, "preferences", {
    enumerable: true,
    get: () => Object.fromEntries(Object.entries(api.getPreferenceValues()).map(([name, value]) => [name, { name, value }])),
  });
  return names;
}
