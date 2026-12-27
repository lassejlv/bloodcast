//! Matches titles and file names with what's typed, scored by [`super::fsearch`].

use std::borrow::Cow;

use crate::search::fsearch::{
    Token, WELL_TOP, at_word, is_delim, name_mask, spelled, token_score, well_found,
};
use crate::search::ranking::{insert_top_k, lower};

/// How deep to look for typos.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum Typos {
    /// One in a word of five letters or more, but not its first letter.
    Few,
    /// The first letter too, and two in a word of eight letters or more.
    Many,
}

/// How well a name matches. Higher scores are better.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) struct Match {
    /// Between names that match equally well, the shorter one scores higher.
    pub(crate) score: i32,
    /// The score without what the name's length costs.
    pub(crate) quality: i32,
    /// Every letter of the query is in the name, in order within each word.
    pub(crate) clean: bool,
}

/// What a name gains for holding several words just as typed, as much as [`spelled`] gives a name
/// that is those words. "Left T" means Left Third and not Top Left Quarter.
const AS_TYPED: i32 = 100;

/// What's typed, as plain words a name must all hold. They can come in any order.
pub(crate) struct Matcher {
    /// The whole query in lowercase.
    text: String,
    few: Vec<Token>,
    /// Empty when no word is long enough to have a typo.
    many: Vec<Token>,
    /// The words run together, when there are several.
    joined: Vec<u8>,
}

impl Matcher {
    pub(crate) fn new(query: &str) -> Self {
        let text = lower(query.trim_ascii());
        let tokens = |deep| -> Vec<Token> {
            text.split_ascii_whitespace()
                .map(|word| Token::new(word.as_bytes(), deep))
                .collect()
        };
        let few = tokens(false);
        let many = if few.iter().any(|word| word.edits > 0) {
            tokens(true)
        } else {
            Vec::new()
        };
        let joined = if few.len() > 1 {
            few.iter()
                .flat_map(|word| word.text.iter().copied())
                .filter(|&byte| !is_delim(byte))
                .collect()
        } else {
            Vec::new()
        };
        Self {
            text,
            few,
            many,
            joined,
        }
    }

    /// The whole query in lowercase.
    pub(crate) fn text(&self) -> &str {
        &self.text
    }

    pub(crate) fn is_empty(&self) -> bool {
        self.few.is_empty()
    }

    /// Whether looking for [`Typos::Many`] can find more than [`Typos::Few`].
    pub(crate) fn takes_typos(&self) -> bool {
        !self.many.is_empty()
    }

    pub(crate) fn find(&self, name: &str, typos: Typos) -> Option<Match> {
        let words = match typos {
            Typos::Many if self.takes_typos() => &self.many,
            _ => &self.few,
        };
        let name = folded(name);
        let name = name.as_bytes();
        let mask = name_mask(name);
        let mut found = Match {
            score: 0,
            quality: 0,
            clean: true,
        };
        for word in words {
            let (score, typo) = token_score(name, None, word.may(mask), word)?;
            found.score += score;
            found.quality += score + length_cost(name, &word.text);
            found.clean &= !typo;
        }
        if !self.joined.is_empty() {
            let mut together = spelled(name, &self.joined);
            if at_word(name, self.text.as_bytes()) {
                together += AS_TYPED;
            }
            found.score += together;
            found.quality += together;
        }
        Some(found)
    }

    /// Finds the query in each name. Looks for [`Typos::Many`] when the best names don't hold it
    /// as typed, unless `settled` says something else does.
    pub(crate) fn find_all(&self, names: &[&str], settled: bool) -> Vec<Option<Match>> {
        let find = |typos| -> Vec<_> { names.iter().map(|name| self.find(name, typos)).collect() };
        let found = find(Typos::Few);
        if settled || !self.takes_typos() {
            return found;
        }
        let mut best: Vec<(i32, &str)> = Vec::with_capacity(WELL_TOP);
        for (name, found) in names.iter().zip(&found) {
            if let Some(found) = found {
                insert_top_k(&mut best, (found.score, *name), WELL_TOP, |a, b| a.0 > b.0);
            }
        }
        if self.well_found(best.into_iter().map(|(_, name)| name)) {
            found
        } else {
            find(Typos::Many)
        }
    }

    /// Whether the best names, best first, hold every longer word much as it was typed.
    pub(crate) fn well_found<'a>(&self, best: impl Iterator<Item = &'a str>) -> bool {
        let best: Vec<_> = best.take(WELL_TOP).map(folded).collect();
        self.few
            .iter()
            .filter(|word| word.edits > 0)
            .all(|word| best.iter().any(|name| well_found(name.as_bytes(), word)))
    }

    /// Whether `name` has the whole query as typed, from the start of a word.
    pub(crate) fn starts_word(&self, name: &str) -> bool {
        at_word(folded(name).as_bytes(), self.text.as_bytes())
    }
}

/// `name` in lowercase, except that A to Z stay: fsearch ignores their case itself, and sees
/// from it where the words in "AlphaBeta" start.
fn folded(name: &str) -> Cow<'_, str> {
    if name.is_ascii() {
        return name.into();
    }
    name.chars()
        .map(|c| {
            if c.is_ascii() {
                c
            } else {
                c.to_lowercase().next().unwrap_or(c)
            }
        })
        .collect::<String>()
        .into()
}

/// What `token_score` took off for the length of `name`, or of the part before its extension
/// when that is the whole `word`.
fn length_cost(name: &[u8], word: &[u8]) -> i32 {
    let start = usize::from(name.len() > 1 && name[0] == b'.');
    let end = start + word.len();
    let whole = name
        .get(start..end)
        .is_some_and(|part| part.eq_ignore_ascii_case(word))
        && name[end..].first().is_none_or(|&byte| byte == b'.')
        && !name[end..].iter().skip(1).any(|&byte| byte == b'.');
    let length = if whole { end } else { name.len() };
    // Never more than 26.
    length.min(80) as i32 / 3
}
