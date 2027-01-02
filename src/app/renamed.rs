//! Carries over what people have from Bloodcast, which is what Cuebar was called up to version 0.5.

use std::{env, fs, io};

use crate::app::native::path_in;

const FOLDER: &str = ".cuebar";
const OLD_FOLDER: &str = ".bloodcast";
const PREFIX: &str = "CUEBAR_";
const OLD_PREFIX: &str = "BLOODCAST_";

/// The titles the app itself can have among the installed ones. An update from Bloodcast keeps the
/// file name it was installed under.
pub(crate) const OWN_TITLES: [&str; 2] = ["Cuebar", "Bloodcast"];

/// Gives the variables set under the old name their new one, for this process and the ones it
/// starts. The old ones go away, so an API key isn't passed on to extensions under a name nobody
/// removes.
///
/// # Safety
///
/// No other thread may be running.
pub(crate) unsafe fn adopt_environment() {
    let names = env::vars_os().filter_map(|(name, _)| name.into_string().ok());
    for (old, new) in renamed_variables(names.collect()) {
        // SAFETY: the caller makes sure that nothing else reads the environment.
        unsafe {
            if let Some(value) = env::var_os(&old).filter(|_| env::var_os(&new).is_none()) {
                env::set_var(&new, value);
            }
            env::remove_var(&old);
        }
    }
}

pub(crate) fn renamed_variables(names: Vec<String>) -> Vec<(String, String)> {
    names
        .into_iter()
        .filter_map(|old| {
            let new = format!("{PREFIX}{}", old.strip_prefix(OLD_PREFIX)?);
            Some((old, new))
        })
        .collect()
}

/// The folder that holds everything the app keeps. Moves the one from Bloodcast here first, and
/// keeps using it where it is when that fails, so the next start can try again.
///
/// The folder has to move in one piece, because the Store recognizes its extensions by their inode.
pub(crate) fn data_folder(home: &str) -> String {
    let data = path_in(home, FOLDER);
    let old = path_in(home, OLD_FOLDER);
    let exists = || fs::symlink_metadata(&data).is_ok();
    if exists() || !fs::metadata(&old).is_ok_and(|folder| folder.is_dir()) {
        return data;
    }
    match fs::rename(&old, &data) {
        // The link is only a convenience, so it doesn't matter when it can't be made.
        Ok(()) => {
            let _ = leave_link(&old);
            data
        }
        // Another copy that starts at the same time can be first.
        Err(_) if exists() => data,
        Err(_) => old,
    }
}

/// Leaves a link, for a copy of Bloodcast that still runs and for what points into the folder, like
/// an editor with the notes open. Windows only lets administrators make one.
#[cfg(unix)]
fn leave_link(old: &str) -> io::Result<()> {
    std::os::unix::fs::symlink(FOLDER, old)
}

#[cfg(not(unix))]
fn leave_link(_old: &str) -> io::Result<()> {
    Ok(())
}
