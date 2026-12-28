const { spawn } = require("node:child_process");

// Runs a command line provider the way the app does for Ask AI.
function run({ argv, cwd, prompt }, signal) {
  return new Promise((resolve) => {
    const failed = () => resolve({ error: "Couldn’t start the AI provider. Check it in Settings." });
    let child;
    // Windows reports a file it can't run right away instead of through the error event.
    try {
      child = spawn(argv[0], argv.slice(1), { cwd, stdio: ["pipe", "pipe", "ignore"], signal, killSignal: "SIGKILL", windowsHide: true });
    } catch {
      return failed();
    }
    let text = "";
    child.stdout.setEncoding("utf8").on("data", (data) => {
      text += data;
      if (text.length > 1048576) child.kill("SIGKILL");
    });
    child.stdin.on("error", () => {});
    child.stdin.end(prompt);
    child.on("error", failed);
    child.on("close", (code) => resolve(code === 0 && text.trim() ? { text: text.trim() } : { error: "The AI provider didn’t answer. Check it in Settings." }));
  });
}

async function ask({ provider, prompt, limit = 16000, tokens }, signal, env = process.env, send = fetch) {
  if (typeof prompt !== "string" || !prompt.trim() || prompt.length > limit) return { error: `Enter a question of up to ${limit.toLocaleString("en")} characters.` };
  const headers = { "Content-Type": "application/json" };
  let url, body;
  if (provider === "ollama") {
    url = "http://127.0.0.1:11434/api/generate";
    const model = env.BLOODCAST_OLLAMA_MODEL || "llama3.2";
    if (/cloud/i.test(model)) return { error: "Choose a local Ollama model." };
    body = { model, prompt, stream: false, options: { num_predict: tokens ?? 768 } };
  } else if (provider === "openai") {
    if (!env.BLOODCAST_OPENAI_KEY) return { error: "Set BLOODCAST_OPENAI_KEY and relaunch Bloodcast." };
    url = "https://api.openai.com/v1/responses";
    headers.Authorization = `Bearer ${env.BLOODCAST_OPENAI_KEY}`;
    body = { model: env.BLOODCAST_OPENAI_MODEL || "gpt-4.1-mini", input: prompt, store: false, max_output_tokens: tokens ?? 1024 };
  } else if (provider === "anthropic") {
    if (!env.BLOODCAST_ANTHROPIC_KEY) return { error: "Set BLOODCAST_ANTHROPIC_KEY and relaunch Bloodcast." };
    url = "https://api.anthropic.com/v1/messages";
    headers["x-api-key"] = env.BLOODCAST_ANTHROPIC_KEY;
    headers["anthropic-version"] = "2023-06-01";
    body = { model: env.BLOODCAST_ANTHROPIC_MODEL || "claude-sonnet-4-6", messages: [{ role: "user", content: prompt }], max_tokens: tokens ?? 1024 };
  } else return { error: "Unknown AI provider." };
  try {
    const response = await send(url, { method: "POST", redirect: "error", headers, body: JSON.stringify(body), signal });
    if (!response.ok) return { error: `Request failed (${response.status}). Check the selected model and credentials.` };
    const result = await response.json();
    const text = result.response ?? result.content?.map((p) => p.text).join("\n") ??
      result.output?.flatMap((p) => p.content ?? []).map((c) => c.text).join("\n");
    return text ? { text: text.slice(0, 48000) } : { error: "No answer returned." };
  } catch {
    return { error: provider === "ollama" ? "Start Ollama on port 11434 and install your local model." : "The request timed out or the service is unavailable." };
  }
}

module.exports = { ask, run };
