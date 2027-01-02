// What a command gets of the app's environment. Everything else stays out, because keys and tokens of other programs are
// often in there, and more so when the app was started from a terminal.

const allowed = new Set([
  "PATH", "HOME", "USER", "LOGNAME", "SHELL", "TZ", "TERM",
  // Language
  "LANG", "LANGUAGE", "__CF_USER_TEXT_ENCODING",
  // Folders
  "TMPDIR", "TMP", "TEMP", "XDG_CONFIG_HOME", "XDG_CONFIG_DIRS", "XDG_DATA_HOME", "XDG_DATA_DIRS", "XDG_CACHE_HOME",
  "XDG_STATE_HOME", "XDG_RUNTIME_DIR",
  // Network. Git reaches its server through the SSH agent.
  "HTTP_PROXY", "HTTPS_PROXY", "ALL_PROXY", "FTP_PROXY", "NO_PROXY", "SSL_CERT_FILE", "SSL_CERT_DIR", "NODE_EXTRA_CA_CERTS", "SSH_AUTH_SOCK",
  // The desktop on Linux, for the clipboard, opening files and notifications
  "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS", "XDG_CURRENT_DESKTOP", "XDG_SESSION_TYPE", "DESKTOP_SESSION",
  // Windows programs don't start without most of these
  "SYSTEMROOT", "SYSTEMDRIVE", "WINDIR", "COMSPEC", "PATHEXT", "OS", "USERPROFILE", "USERNAME", "USERDOMAIN", "COMPUTERNAME",
  "HOMEDRIVE", "HOMEPATH", "APPDATA", "LOCALAPPDATA", "PROGRAMDATA", "ALLUSERSPROFILE", "PUBLIC", "PROGRAMFILES",
  "PROGRAMFILES(X86)", "PROGRAMW6432", "COMMONPROGRAMFILES", "COMMONPROGRAMFILES(X86)", "COMMONPROGRAMW6432",
  "PROCESSOR_ARCHITECTURE", "NUMBER_OF_PROCESSORS",
  // PowerShell looks through every module again when it can't find its cache, which can take longer than a command waits
  "PSMODULEPATH", "PSMODULEANALYSISCACHEPATH",
]);

export const commandEnvironment = (env: NodeJS.ProcessEnv): NodeJS.ProcessEnv => Object.fromEntries(
  Object.entries(env).filter(([name]) => allowed.has(name.toUpperCase()) || /^LC_[A-Z]+$/.test(name)),
);
