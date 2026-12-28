//! Background jobs, and the child processes that run them.

use std::io::{self, ErrorKind, Read, Write};
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::OnceLock;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::mpsc::{self, Receiver, RecvTimeoutError, TryRecvError};
use std::time::{Duration, Instant};
use std::{env, fs, mem, thread};

use serde_json::json;

use crate::app::r#loop::host_error;
use crate::app::native::{on_windows, path_in};
use crate::app::state::{Page, State};
use crate::app::toasts::{Tone, settle, toast};
use crate::features::ai::assistant::{finish_ask, provider_name};
use crate::features::answers::conversions::finish_rates;
use crate::features::intents::finish_reader;
use crate::features::saved::history::finish_ocr;
use crate::search::applications::InstalledApp;
use crate::search::index::update_apps;

/// The most bytes one read of a child's output takes.
const CHUNK: usize = 65536;
/// Chunks held for the loop before a child has to wait to write more.
const WAITING_CHUNKS: usize = 16;
/// How often a wait on a child looks at its output and its deadline.
const CHILD_POLL: Duration = Duration::from_millis(2);
/// How long a finished child's last errors may take to arrive.
const LAST_WORDS: Duration = Duration::from_millis(200);
/// Where [`now_ns`] starts. Zero means "not set" in the state, and times may lie before the start.
const CLOCK_START: u64 = 86_400_000_000_000;

#[derive(Debug, Clone)]
pub(crate) struct Job {
    pub(crate) kind: String,
    pub(crate) argv: Vec<String>,
    pub(crate) cwd: String,
    pub(crate) input: Vec<u8>,
    pub(crate) note: String,
    pub(crate) seq: u64,
    pub(crate) seconds: u64,
}

impl Default for Job {
    fn default() -> Self {
        Self {
            kind: String::new(),
            argv: Vec::new(),
            cwd: String::new(),
            input: Vec::new(),
            note: String::new(),
            seq: 0,
            seconds: 30,
        }
    }
}

/// What a child writes, as it arrives.
type Chunks = Receiver<io::Result<Vec<u8>>>;

/// How a child ended.
#[derive(Debug)]
pub(crate) struct Finished {
    /// The exit code, or `None` when a signal ended the child.
    pub(crate) code: Option<i32>,
    /// What it wrote to a piped stderr.
    pub(crate) stderr: Vec<u8>,
}

/// A child process with piped stdin and stdout, in a process group of its own.
///
/// Dropping it kills the whole group and reaps the child.
#[derive(Debug)]
pub(crate) struct PipeChild {
    child: Child,
    tree: tree::Tree,
    stdin: Option<ChildStdin>,
    stdout: Chunks,
    stderr: Option<Chunks>,
    /// Output that arrived while the child was being written to.
    early: Vec<u8>,
    errors: Vec<u8>,
    deadline: Option<Instant>,
    reaped: bool,
}

impl PipeChild {
    /// Starts `cmd` with piped stdin and stdout. The caller decides where stderr goes.
    ///
    /// Reads, writes and [`close`](Self::close) fail with [`ErrorKind::TimedOut`] once `timeout`
    /// has passed.
    pub(crate) fn spawn(mut cmd: Command, timeout: Option<Duration>) -> io::Result<Self> {
        cmd.stdin(Stdio::piped()).stdout(Stdio::piped());
        tree::prepare(&mut cmd);
        let deadline = timeout.map(|timeout| Instant::now() + timeout);
        let mut child = cmd.spawn()?;
        let tree = tree::Tree::of(&child);
        match Self::pipes(&mut child) {
            Ok((stdin, stdout, stderr)) => Ok(Self {
                child,
                tree,
                stdin,
                stdout,
                stderr,
                early: Vec::new(),
                errors: Vec::new(),
                deadline,
                reaped: false,
            }),
            Err(error) => {
                tree.kill(&mut child);
                let _ = child.wait();
                Err(error)
            }
        }
    }

    fn pipes(child: &mut Child) -> io::Result<(Option<ChildStdin>, Chunks, Option<Chunks>)> {
        let stdout = child.stdout.take().ok_or(ErrorKind::BrokenPipe)?;
        let stdout = read_in_background(stdout)?;
        let stderr = child.stderr.take().map(read_in_background).transpose()?;
        Ok((child.stdin.take(), stdout, stderr))
    }

    /// Writes all of `bytes`, and keeps taking the child's output so neither side gets stuck.
    pub(crate) fn write_all(&mut self, bytes: &[u8]) -> io::Result<()> {
        if bytes.is_empty() {
            return Ok(());
        }
        let mut stdin = self.stdin.take().ok_or(ErrorKind::BrokenPipe)?;
        let bytes = bytes.to_vec();
        let (done, written) = mpsc::channel();
        thread::Builder::new().spawn(move || {
            let result = stdin.write_all(&bytes);
            // Nobody listens any more when the write ran out of time.
            let _ = done.send((stdin, result));
        })?;
        loop {
            match written.recv_timeout(CHILD_POLL) {
                Ok((stdin, result)) => {
                    self.stdin = Some(stdin);
                    return result;
                }
                Err(RecvTimeoutError::Disconnected) => return Err(ErrorKind::BrokenPipe.into()),
                Err(RecvTimeoutError::Timeout) => {
                    self.check_deadline()?;
                    self.take_ready();
                }
            }
        }
    }

    /// Tells the child that no more input is coming.
    pub(crate) fn close_stdin(&mut self) {
        self.stdin = None;
    }

    /// Appends the output that is ready and returns how much there was, without waiting.
    ///
    /// Zero means the child closed its stdout. [`ErrorKind::WouldBlock`] means there is nothing
    /// yet, and [`ErrorKind::TimedOut`] that the child used up its time.
    pub(crate) fn read_available(&mut self, buffer: &mut Vec<u8>) -> io::Result<usize> {
        self.check_deadline()?;
        self.take_errors();
        if !self.early.is_empty() {
            let count = self.early.len();
            buffer.append(&mut self.early);
            return Ok(count);
        }
        match self.stdout.try_recv() {
            Ok(chunk) => {
                let chunk = chunk?;
                buffer.extend_from_slice(&chunk);
                Ok(chunk.len())
            }
            Err(TryRecvError::Empty) => Err(ErrorKind::WouldBlock.into()),
            Err(TryRecvError::Disconnected) => Ok(0),
        }
    }

    /// Closes stdin, waits for the child to end and returns its exit code and errors.
    pub(crate) fn close(mut self) -> io::Result<Finished> {
        self.close_stdin();
        let status = loop {
            if let Some(status) = self.child.try_wait()? {
                break status;
            }
            self.check_deadline()?;
            self.take_ready();
            thread::sleep(CHILD_POLL);
        };
        self.reaped = true;
        if let Some(stderr) = &self.stderr {
            // Something the child started may keep stderr open, so this can't wait for its end.
            let until = Instant::now() + LAST_WORDS;
            while let Ok(Ok(chunk)) =
                stderr.recv_timeout(until.saturating_duration_since(Instant::now()))
            {
                self.errors.extend_from_slice(&chunk);
            }
        }
        Ok(Finished {
            code: status.code(),
            stderr: mem::take(&mut self.errors),
        })
    }

    fn check_deadline(&self) -> io::Result<()> {
        match self.deadline {
            Some(deadline) if Instant::now() >= deadline => Err(ErrorKind::TimedOut.into()),
            _ => Ok(()),
        }
    }

    fn take_ready(&mut self) {
        while let Ok(Ok(chunk)) = self.stdout.try_recv() {
            self.early.extend_from_slice(&chunk);
        }
        self.take_errors();
    }

    fn take_errors(&mut self) {
        if let Some(stderr) = &self.stderr {
            while let Ok(Ok(chunk)) = stderr.try_recv() {
                self.errors.extend_from_slice(&chunk);
            }
        }
    }
}

impl Drop for PipeChild {
    fn drop(&mut self) {
        if !self.reaped {
            self.tree.kill(&mut self.child);
            let _ = self.child.wait();
        }
    }
}

/// Reads `pipe` on a thread, because the standard library can't poll one. The channel closes at the
/// end of the output.
fn read_in_background(mut pipe: impl Read + Send + 'static) -> io::Result<Chunks> {
    let (chunks, received) = mpsc::sync_channel(WAITING_CHUNKS);
    thread::Builder::new().spawn(move || {
        let mut chunk = vec![0; CHUNK];
        loop {
            let result = match pipe.read(&mut chunk) {
                Ok(0) => return,
                Ok(count) => Ok(chunk[..count].to_vec()),
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                Err(error) => Err(error),
            };
            let failed = result.is_err();
            if chunks.send(result).is_err() || failed {
                return;
            }
        }
    })?;
    Ok(received)
}

#[cfg(unix)]
mod tree {
    use std::os::unix::process::CommandExt;
    use std::process::{Child, Command};

    use rustix::process::{Pid, Signal, kill_process_group};

    /// The process group a child leads.
    #[derive(Debug)]
    pub(super) struct Tree(Option<Pid>);

    pub(super) fn prepare(cmd: &mut Command) {
        cmd.process_group(0);
    }

    impl Tree {
        pub(super) fn of(child: &Child) -> Self {
            Self(i32::try_from(child.id()).ok().and_then(Pid::from_raw))
        }

        /// Kills everything in the group, or the child alone if there is no group.
        pub(super) fn kill(&self, child: &mut Child) {
            let killed = self
                .0
                .is_some_and(|group| kill_process_group(group, Signal::KILL).is_ok());
            if !killed {
                let _ = child.kill();
            }
        }
    }
}

#[cfg(windows)]
mod tree {
    use std::os::windows::io::{AsRawHandle, FromRawHandle, OwnedHandle};
    use std::os::windows::process::CommandExt;
    use std::process::{Child, Command};
    use std::ptr;

    use windows_sys::Win32::System::JobObjects::{
        AssignProcessToJobObject, CreateJobObjectW, TerminateJobObject,
    };
    use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

    /// The job a child and everything it starts belong to.
    #[derive(Debug)]
    pub(super) struct Tree(Option<OwnedHandle>);

    pub(super) fn prepare(cmd: &mut Command) {
        cmd.creation_flags(CREATE_NO_WINDOW);
    }

    impl Tree {
        pub(super) fn of(child: &Child) -> Self {
            // SAFETY: both pointers may be null, for default security and no name.
            let job = unsafe { CreateJobObjectW(ptr::null(), ptr::null()) };
            if job.is_null() {
                return Self(None);
            }
            // SAFETY: the job handle was just created and nothing else owns it.
            let job = unsafe { OwnedHandle::from_raw_handle(job) };
            // SAFETY: `job` and `child` keep both handles open during the call.
            let assigned =
                unsafe { AssignProcessToJobObject(job.as_raw_handle(), child.as_raw_handle()) };
            Self((assigned != 0).then_some(job))
        }

        /// Kills everything in the job, or the child alone if there is no job.
        pub(super) fn kill(&self, child: &mut Child) {
            let killed = self.0.as_ref().is_some_and(|job| {
                // SAFETY: `job` keeps the handle open during the call.
                unsafe { TerminateJobObject(job.as_raw_handle(), 1) != 0 }
            });
            if !killed {
                let _ = child.kill();
            }
        }
    }
}

/// Nanoseconds from an arbitrary fixed point, for deadlines and elapsed time. Never zero.
pub(crate) fn now_ns() -> u64 {
    static START: OnceLock<Instant> = OnceLock::new();
    let elapsed = START.get_or_init(Instant::now).elapsed().as_nanos();
    CLOCK_START + u64::try_from(elapsed).expect("the app runs for less than 500 years")
}

/// Replaces the file at `path` in one step, so a crash leaves the old one.
pub(crate) fn write_atomic(path: &str, data: &[u8]) -> io::Result<()> {
    static SERIAL: AtomicU64 = AtomicU64::new(0);
    let target = std::path::Path::new(path);
    let name = target.file_name().ok_or(ErrorKind::InvalidInput)?;
    let mut staged = std::ffi::OsString::from(".");
    staged.push(name);
    staged.push(format!(
        ".tmp-{}-{}",
        std::process::id(),
        SERIAL.fetch_add(1, Ordering::Relaxed)
    ));
    let staged = target.with_file_name(staged);
    let mut options = fs::OpenOptions::new();
    options.write(true).create_new(true);
    #[cfg(unix)]
    std::os::unix::fs::OpenOptionsExt::mode(&mut options, 0o644);
    let mut file = options.open(&staged)?;
    let written = file.write_all(data);
    drop(file);
    let result = written.and_then(|()| fs::rename(&staged, target));
    if result.is_err() {
        let _ = fs::remove_file(&staged);
    }
    result
}

/// The path of the running program.
pub(crate) fn self_path() -> Option<String> {
    let path = env::current_exe().ok()?;
    // macOS reports the link the program was started through.
    let path = if cfg!(target_os = "macos") {
        fs::canonicalize(&path).unwrap_or(path)
    } else {
        path
    };
    path.into_os_string().into_string().ok()
}

/// The folder of the running program.
pub(crate) fn self_folder() -> Option<String> {
    let path = self_path()?;
    let folder = std::path::Path::new(&path).parent()?;
    folder.to_str().map(str::to_owned)
}

/// A command from its program and arguments, or nothing when no program is named.
pub(crate) fn argv_command(argv: &[String]) -> Option<Command> {
    let (program, arguments) = argv.split_first()?;
    if program.is_empty() {
        return None;
    }
    let mut command = Command::new(program);
    command.args(arguments);
    Some(command)
}

pub(crate) fn lane(kind: &str) -> u64 {
    match kind {
        "runtime" => 0,
        "read" => 1,
        "index" => 3,
        "ask" => 4,
        _ => 2,
    }
}

/// The path of a helper that ships next to the program, or `""`.
pub(crate) fn helper_path(name: &str) -> String {
    let Some(folder) = self_folder() else {
        return String::new();
    };
    let helper = path_in(&folder, name);
    if fs::symlink_metadata(&helper).is_ok() {
        helper
    } else {
        String::new()
    }
}

pub(crate) fn request_job(s: &mut State, job: Job) {
    s.jobs.retain(|other| lane(&other.kind) != lane(&job.kind));
    s.jobs.push(job);
}

pub(crate) fn next_job(s: &mut State, at: u64) -> Option<Job> {
    let newest = s.jobs.iter().rposition(|job| lane(&job.kind) == at)?;
    let job = s.jobs.remove(newest);
    s.jobs.retain(|other| lane(&other.kind) != at);
    Some(job)
}

pub(crate) fn stale(s: &State, job: &Job) -> bool {
    match job.kind.as_str() {
        "index" => job.seq != s.app_revision,
        "read" => s.query != job.note || s.page != Page::Home || !s.visible,
        "ask" => !s.asking || s.ask_id != job.seq,
        _ => false,
    }
}

pub(crate) fn start_job(job: &Job) -> Option<PipeChild> {
    let mut command = argv_command(&job.argv)?;
    if !job.cwd.is_empty() {
        command.current_dir(&job.cwd);
    }
    command.stderr(Stdio::null());
    let timeout = (job.seconds > 0).then(|| Duration::from_secs(job.seconds));
    let mut child = PipeChild::spawn(command, timeout).ok()?;
    child.write_all(&job.input).ok()?;
    child.close_stdin();
    Some(child)
}

/// Moves one lane on: reads from its child, finishes it, or starts the next job waiting for it.
pub(crate) fn advance(
    s: &mut State,
    slot: Option<PipeChild>,
    running: &mut Job,
    buffer: &mut Vec<u8>,
    at: u64,
) -> Option<PipeChild> {
    let next = next_job(s, at);
    if let Some(mut child) = slot {
        let limit = if running.kind == "index" {
            16_777_216
        } else {
            1_048_576
        };
        let ended = if next.is_some() || stale(s, running) {
            false
        } else {
            match child.read_available(buffer).map_err(|error| error.kind()) {
                Ok(1..) | Err(ErrorKind::WouldBlock) if buffer.len() <= limit => {
                    return Some(child);
                }
                Ok(0) => true,
                Ok(_) | Err(ErrorKind::WouldBlock | ErrorKind::TimedOut) => false,
                Err(_) => true,
            }
        };
        if ended {
            let code = child.close().ok().and_then(|done| done.code);
            let code = code.map_or(1, |code| u8::try_from(code).unwrap_or(1));
            finish_job(s, running, code, &String::from_utf8_lossy(buffer));
        } else {
            drop(child);
            finish_job(s, running, 1, "");
        }
        *running = Job::default();
        *buffer = Vec::new();
    }
    let job = next?;
    let child = start_job(&job);
    if child.is_some() {
        *running = Job {
            argv: Vec::new(),
            cwd: String::new(),
            input: Vec::new(),
            ..job
        };
    } else {
        finish_job(s, &job, 2, "");
    }
    child
}

pub(crate) fn finish_job(s: &mut State, job: &Job, code: u8, text: &str) {
    match job.kind.as_str() {
        "index" => {
            if code != 0 || stale(s, job) {
                return;
            }
            if let Ok(apps) = serde_json::from_str::<Vec<InstalledApp>>(text) {
                update_apps(s, &apps);
            }
        }
        "read" => match code {
            0 => finish_reader(s, &job.note, text),
            2 => s.reader_off = true,
            _ => {}
        },
        "ask" => {
            if stale(s, job) {
                return;
            }
            if job.note == "codex" || job.note == "claude" {
                let name = provider_name(&job.note);
                let error = match code {
                    0 => format!("{name} returned no answer."),
                    2 => format!("Couldn’t start {name}. Check the installation."),
                    _ => format!("{name} failed. Check your login and model in Terminal."),
                };
                finish_ask(s, if code == 0 { text.trim_ascii() } else { "" }, &error);
                return;
            }
            let error = match code {
                0 => "No answer returned.",
                2 => "Turn on Apple Intelligence or use Ollama.",
                _ => "Couldn’t answer on this Mac. Try a shorter question.",
            };
            finish_ask(s, text.trim_ascii(), error);
        }
        "ocr" => {
            // Without a language pack Windows can't read images itself, but Tesseract might.
            if code == 2
                && on_windows()
                && let Some(item) = s.media.iter().find(|item| item.id == job.note)
            {
                s.outbox
                    .push(format!(r#"{{"op":"ocr","png":{}}}"#, json!(item.data)));
                return;
            }
            finish_ocr(s, text.trim_ascii(), "No readable text was found.");
        }
        "rates" => finish_rates(s, if code == 0 { text } else { "" }),
        "runtime" => {
            s.fetching = false;
            s.changed = true;
            if code == 0 {
                settle(s);
                return;
            }
            host_error(s);
            toast(
                s,
                Tone::Failure,
                "Couldn’t download extension support. Check your connection.",
            );
        }
        _ => {}
    }
}

#[cfg(all(test, unix))]
mod tests {
    use super::*;

    fn shell(script: &str) -> Command {
        let mut command = Command::new("/bin/sh");
        command.args(["-c", script]);
        command
    }

    /// Reads until the child ends its output or fails.
    fn read_out(child: &mut PipeChild) -> io::Result<Vec<u8>> {
        let mut output = Vec::new();
        loop {
            match child.read_available(&mut output) {
                Ok(0) => return Ok(output),
                Ok(_) => {}
                Err(error) if error.kind() == ErrorKind::WouldBlock => thread::sleep(CHILD_POLL),
                Err(error) => return Err(error),
            }
        }
    }

    #[test]
    fn a_child_echoes_more_than_its_pipes_hold() {
        let sent = b"0123456789abcdef".repeat(200_000);
        let mut child = PipeChild::spawn(Command::new("cat"), None).unwrap();
        child.write_all(&sent).unwrap();
        child.close_stdin();
        assert!(read_out(&mut child).unwrap() == sent);
        assert_eq!(child.close().unwrap().code, Some(0));
    }

    #[test]
    fn a_child_reports_its_exit_code_and_errors() {
        let mut command = shell("echo out; echo wrong >&2; exit 3");
        command.stderr(Stdio::piped());
        let mut child = PipeChild::spawn(command, None).unwrap();
        assert_eq!(read_out(&mut child).unwrap(), b"out\n");
        let done = child.close().unwrap();
        assert_eq!((done.code, &done.stderr[..]), (Some(3), &b"wrong\n"[..]));
    }

    #[test]
    fn a_child_that_uses_up_its_time_is_killed() {
        let timeout = Some(Duration::from_millis(100));
        let start = Instant::now();
        let mut child = PipeChild::spawn(shell("sleep 30"), timeout).unwrap();
        let error = read_out(&mut child).unwrap_err();
        assert_eq!(error.kind(), ErrorKind::TimedOut);
        drop(child);

        // It may also close its output and carry on, or never read its input.
        let mut child = PipeChild::spawn(shell("exec >&-; sleep 30"), timeout).unwrap();
        assert!(read_out(&mut child).unwrap().is_empty());
        assert_eq!(child.close().unwrap_err().kind(), ErrorKind::TimedOut);
        let mut child = PipeChild::spawn(shell("sleep 30"), timeout).unwrap();
        let error = child.write_all(&vec![0; 1_000_000]).unwrap_err();
        assert_eq!(error.kind(), ErrorKind::TimedOut);
        drop(child);
        assert!(start.elapsed() < Duration::from_secs(10));
    }

    #[test]
    fn dropping_a_child_kills_what_it_started() {
        let mut child = PipeChild::spawn(shell("sleep 30 & echo $!; wait"), None).unwrap();
        let mut output = Vec::new();
        while !output.ends_with(b"\n") {
            match child.read_available(&mut output) {
                Err(error) if error.kind() == ErrorKind::WouldBlock => thread::sleep(CHILD_POLL),
                result => assert!(result.unwrap() > 0),
            }
        }
        let pid = String::from_utf8(output).unwrap().trim().parse().unwrap();
        let pid = rustix::process::Pid::from_raw(pid).unwrap();
        drop(child);
        // An orphan stays a zombie until init collects it, so look at its state where there is one.
        let ended = || {
            fs::read_to_string(format!("/proc/{}/stat", pid.as_raw_nonzero())).map_or_else(
                |_| rustix::process::test_kill_process(pid).is_err(),
                |stat| stat.contains(") Z "),
            )
        };
        let start = Instant::now();
        while !ended() {
            assert!(
                start.elapsed() < Duration::from_secs(5),
                "{pid:?} still runs"
            );
            thread::sleep(CHILD_POLL);
        }
    }

    #[test]
    fn writing_a_file_replaces_it_and_leaves_nothing_behind() {
        let folder = env::temp_dir().join(format!("bloodcast-jobs-{}", std::process::id()));
        fs::create_dir_all(&folder).unwrap();
        let path = path_in(folder.to_str().unwrap(), "settings.json");
        write_atomic(&path, b"one").unwrap();
        write_atomic(&path, b"two").unwrap();
        assert_eq!(fs::read(&path).unwrap(), b"two");
        assert!(write_atomic(folder.to_str().unwrap(), b"three").is_err());
        assert_eq!(fs::read_dir(&folder).unwrap().count(), 1);
        fs::remove_dir_all(&folder).unwrap();
    }
}
