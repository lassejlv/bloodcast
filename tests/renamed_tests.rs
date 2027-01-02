use std::path::PathBuf;
use std::{env, fs, process};

use crate::app::renamed::{data_folder, renamed_variables};

/// A home folder of its own for each test, removed afterwards.
struct Home(PathBuf);

impl Home {
    fn new(name: &str) -> Self {
        let path = env::temp_dir().join(format!("cuebar-renamed-{name}-{}", process::id()));
        fs::create_dir(&path).expect("the test folder is new");
        Self(path)
    }

    fn data_folder(&self) -> PathBuf {
        data_folder(self.0.to_str().expect("the test folder is UTF-8")).into()
    }

    fn write(&self, name: &str, text: &str) {
        let path = self.0.join(name);
        fs::create_dir_all(path.parent().expect("the file is in a folder")).expect("it is made");
        fs::write(path, text).expect("the file is written");
    }

    fn read(&self, name: &str) -> String {
        fs::read_to_string(self.0.join(name)).expect("the file is there")
    }
}

impl Drop for Home {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

const KEPT: [&str; 7] = [
    "settings.json",
    "shortcuts.json",
    "notes/shopping.md",
    "extensions/uuid-generator/.bloodcast-install",
    "storage/uuid-generator/preferences.json",
    "storage/clipboard.vault",
    "runtime/0123/Bridge",
];

#[test]
fn a_new_home_uses_the_new_folder() {
    let home = Home::new("new");
    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    assert_eq!(fs::read_dir(&home.0).expect("it opens").count(), 0);
}

#[test]
fn everything_from_bloodcast_moves_in_one_piece() {
    let home = Home::new("moves");
    for name in KEPT {
        home.write(&format!(".bloodcast/{name}"), name);
    }
    #[cfg(unix)]
    let inode = |path: &str| {
        use std::os::unix::fs::MetadataExt;
        fs::metadata(home.0.join(path)).expect("it exists").ino()
    };
    #[cfg(unix)]
    let before = inode(".bloodcast/extensions/uuid-generator");

    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    for name in KEPT {
        assert_eq!(home.read(&format!(".cuebar/{name}")), name);
    }
    #[cfg(unix)]
    {
        assert_eq!(inode(".cuebar/extensions/uuid-generator"), before);
        assert_eq!(
            fs::read_link(home.0.join(".bloodcast")).expect("a link stays behind"),
            PathBuf::from(".cuebar")
        );
        home.write(".bloodcast/notes/late.md", "from a copy that still runs");
        assert_eq!(
            home.read(".cuebar/notes/late.md"),
            "from a copy that still runs"
        );
    }

    home.write(".cuebar/settings.json", "changed");
    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    assert_eq!(home.read(".cuebar/settings.json"), "changed");
}

#[test]
fn a_folder_that_is_already_there_is_never_replaced() {
    let home = Home::new("both");
    home.write(".bloodcast/settings.json", "old");
    home.write(".cuebar/settings.json", "new");
    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    assert_eq!(home.read(".cuebar/settings.json"), "new");
    assert_eq!(home.read(".bloodcast/settings.json"), "old");
}

#[cfg(unix)]
#[test]
fn a_linked_folder_keeps_pointing_at_its_files() {
    let home = Home::new("linked");
    home.write("dotfiles/launcher/settings.json", "kept");
    std::os::unix::fs::symlink("dotfiles/launcher", home.0.join(".bloodcast"))
        .expect("the link is made");
    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    assert_eq!(home.read(".cuebar/settings.json"), "kept");
    assert_eq!(home.read(".bloodcast/settings.json"), "kept");
    assert_eq!(home.read("dotfiles/launcher/settings.json"), "kept");
}

#[cfg(unix)]
#[test]
fn a_folder_that_cannot_move_is_used_where_it_is() {
    use std::os::unix::fs::PermissionsExt;
    let home = Home::new("locked");
    home.write(".bloodcast/settings.json", "kept");
    let allow = |mode| {
        fs::set_permissions(&home.0, fs::Permissions::from_mode(mode)).expect("the mode changes");
    };
    allow(0o500);
    // Root can write anywhere.
    let locked = fs::create_dir(home.0.join("probe")).is_err();
    let data = home.data_folder();
    allow(0o700);
    if locked {
        assert_eq!(data, home.0.join(".bloodcast"));
    }
    assert_eq!(home.data_folder(), home.0.join(".cuebar"));
    assert_eq!(home.read(".cuebar/settings.json"), "kept");
}

#[test]
fn only_variables_with_the_old_prefix_are_renamed() {
    let names = [
        "BLOODCAST_HOME",
        "BLOODCAST_OPENAI_KEY",
        "CUEBAR_HOME",
        "PATH",
        "MY_BLOODCAST_X",
    ];
    assert_eq!(
        renamed_variables(names.map(str::to_owned).to_vec()),
        [
            ("BLOODCAST_HOME", "CUEBAR_HOME"),
            ("BLOODCAST_OPENAI_KEY", "CUEBAR_OPENAI_KEY"),
        ]
        .map(|(old, new)| (old.to_owned(), new.to_owned()))
    );
}
