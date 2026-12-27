//! Name matching and scoring from fsearch, for one name at a time.
//!
//! Copied from <https://github.com/noahdunnagan/fsearch> at commit
//! 4bc11ced (v0.2.2), files `src/query.rs` and `src/index.rs`.
//! Copyright (c) 2026 Noah Dunnagan, MIT License, see `LICENSE` in this folder.
//!
//! The crate itself only builds for macOS, and it indexes the whole disk. This
//! is the part that scores a name, which needs neither. Everything is as in
//! the original, formatting included, except:
//! - `Token` and `token_score` only have the fuzzy mode, without the query
//!   language, and `token_score` also says whether it took a typo.
//! - `pub` items are private or `pub(super)`.

/// One typed word.
pub(super) struct Token {
    pub(super) text: Vec<u8>,
    mask: u64,
    /// Edits a typo match may take (`typo_score`): 0 when the token takes no
    /// typos.
    pub(super) edits: u32,
    /// Typos that cost a wider search: a wrong, extra,
    /// missing or swapped first letter, and a second edit past what one
    /// edit leaves possible. Otherwise a typo match keeps the first letter.
    deep: bool,
    /// `start_bit` of the first letter when the token takes typos,
    /// and when deep with two edits of the second: unless the first letter
    /// is wrong, extra, missing or swapped and the rest right, a typo match
    /// is in a word starting with one of them.
    start: u64,
    /// The char classes past the first char: a name the token matches deep
    /// with a wrong, extra, missing or swapped first letter has them all.
    rest: u64,
}

/// What a name's bitmaps or mask leave possible for a token: a clean match,
/// a typo match, a space in it (a word to look for typos in). Each is true
/// unless the work it gates is sure to fail.
type May = (bool, bool, bool);

impl Token {
    /// A lowercase word, which must not be empty.
    pub(super) fn new(text: &[u8], deep: bool) -> Token {
        let mut t = Token { text: text.to_vec(), mask: char_mask(text), edits: 0, deep: false, start: 0, rest: 0 };
        t.set_typos(deep);
        t
    }

    /// Can a name with mask `m` (`index::name_mask`) match? Cleanly it has
    /// every char class; with a typo, a word starts like the token and it
    /// lacks at most `lacks` of the `loose` classes (an edit costs one at
    /// most), or, deep, the classes past the first char are all there (see
    /// `TokenBits::words`).
    #[inline(always)]
    pub(super) fn may(&self, m: u64) -> May {
        let miss = self.mask & !m;
        let near = (miss & !self.loose() == 0) & (miss.count_ones() <= self.lacks()) & (m & self.start != 0);
        (miss == 0, (self.edits > 0) & (near | self.deep & (self.rest & !m == 0)), m & char_bit(b' ') != 0)
    }

    /// How many classes a typo match may lack.
    fn lacks(&self) -> u32 {
        if self.deep { self.edits } else { 1 }
    }

    /// The classes a typo match may lack: any, deep with two edits (the
    /// first letter may be extra), else all but the first letter's.
    fn loose(&self) -> u64 {
        if self.deep && self.edits > 1 { self.mask } else { self.mask & !char_bit(self.text[0]) }
    }

    /// Set `edits`, `start` and `rest` for `deep`.
    fn set_typos(&mut self, deep: bool) {
        self.edits = typo_edits(&self.text);
        self.deep = deep && self.edits > 0;
        self.rest = self.text.iter().skip(1).fold(0, |m, &b| m | char_bit(b));
        self.start = match self.edits {
            0 => 0,
            e => start_bit(self.text[0]) | if self.deep && e > 1 { start_bit(self.text[1]) } else { 0 },
        };
    }
}

/// Fuzzy words this long forgive one typo, and this long two (see
/// `typo_score`).
const TYPO_MIN_LEN: usize = 5;

const TYPO2_MIN_LEN: usize = 8;

/// What a typo costs, so clean matches of the same quality rank first.
const TYPO_COST: i32 = 60;

/// How many edits a token's typo matches may take.
fn typo_edits(text: &[u8]) -> u32 {
    (text.len() >= TYPO_MIN_LEN) as u32 + (text.len() >= TYPO2_MIN_LEN) as u32
}

/// How many top hits `Searcher::well_found` looks at.
pub(super) const WELL_TOP: usize = 8;

#[inline(always)]
fn fold(b: u8) -> u8 {
    b | (((b.wrapping_sub(b'A') < 26) as u8) << 5)
}

#[derive(Clone, Copy, PartialEq)]
enum Class {
    Lower,
    Upper,
    Digit,
    Delim,
    Other,
}

#[inline(always)]
fn class(b: u8) -> Class {
    match b {
        b'a'..=b'z' => Class::Lower,
        b'A'..=b'Z' => Class::Upper,
        b'0'..=b'9' => Class::Digit,
        b' ' | b'_' | b'-' | b'.' | b'/' | b'(' | b')' | b'[' | b']' | b',' | b'+' | b'@' => Class::Delim,
        _ => Class::Other,
    }
}

const SCORE_MATCH: i32 = 16;

const GAP_START: i32 = -3;

const GAP_EXT: i32 = -1;

const BONUS_BOUNDARY: i32 = 8;

const BONUS_CAMEL: i32 = 7;

const BONUS_CONSEC: i32 = 4;

#[inline(always)]
fn bonus(prev: Class, cur: Class) -> i32 {
    match (prev, cur) {
        (Class::Delim, c) if c != Class::Delim => BONUS_BOUNDARY,
        (Class::Lower, Class::Upper) | (Class::Lower | Class::Upper, Class::Digit) => BONUS_CAMEL,
        _ => 0,
    }
}

/// A dotfile named as typed past its dot ("keep" for .keep) is meant as
/// much as a visible name: its placement undoes the hidden-file tweak and
/// puts it above a stem match ("keep" for keep.icon).
const DOT_WHOLE: i32 = 16;

/// The placement bonus uncapped (see `fuzzy_score_capped`).
const FULL: i32 = 100 + DOT_WHOLE;

/// A name's 64 bytes in the index from its start, if it is no longer
/// (`Index::uname_wide`): what follows it is masked off.
type Wide<'a> = Option<&'a [u8; 64]>;

/// `fuzzy_score` with the whole-name/stem/prefix bonus capped at `cap`.
fn fuzzy_score_capped(name: &[u8], wide: Wide, q: &[u8], cap: i32) -> Option<i32> {
    if let Some(s) = prefix_score(name, q, cap) {
        return Some(s);
    }
    #[cfg(not(target_arch = "aarch64"))]
    let _ = wide;
    #[cfg(target_arch = "aarch64")]
    if name.len() <= 64 && q.len() <= 32 {
        if let Some(w) = wide {
            return fuzzy_masked(name, w, q, cap);
        }
        let mut buf = [0u8; 64];
        buf[..name.len()].copy_from_slice(name);
        return fuzzy_masked(name, &buf, q, cap);
    }
    // Leftmost-ending match: jump to each query byte in turn (memchr is
    // SIMD; most names fail on the first or second byte).
    let mut end = 0;
    let mut from = 0;
    for &c in q {
        end = from + find_folded(&name[from..], c)?;
        from = end + 1;
    }
    let next = |k: usize, from: usize, to: usize| Some(from + find_folded(&name[from..=to], q[k])?);
    fuzzy_from(name, q, cap, end, next, |k, to| rfind_folded(&name[..to], q[k]))
}

/// A name's first `len` (at most 64) bytes from `src`, ASCII-folded: where
/// a byte is in them, as one 64-bit mask (bit p for position p), takes a
/// few NEON compares over the whole name at once.
#[cfg(target_arch = "aarch64")]
struct Folded {
    v: [std::arch::aarch64::uint8x16_t; 4],
    valid: u64,
}

#[cfg(target_arch = "aarch64")]
impl Folded {
    #[inline(always)]
    fn new(src: &[u8; 64], len: usize) -> Folded {
        use std::arch::aarch64::*;
        // Safety (here and below): NEON is part of aarch64; loads stay in `src`.
        let v = std::array::from_fn(|i| unsafe {
            let x = vld1q_u8(src.as_ptr().add(16 * i));
            vorrq_u8(x, vandq_u8(vcltq_u8(vsubq_u8(x, vdupq_n_u8(b'A')), vdupq_n_u8(26)), vdupq_n_u8(0x20)))
        });
        Folded { v, valid: u64::MAX.checked_shr(64 - len as u32).unwrap_or(0) }
    }

    /// Where bytes folding to `c` are.
    #[inline(always)]
    fn places(&self, c: u8) -> u64 {
        use std::arch::aarch64::*;
        self.pack(|x| unsafe { vceqq_u8(x, vdupq_n_u8(c)) })
    }

    /// Where ASCII digits are.
    #[inline(always)]
    fn digits(&self) -> u64 {
        use std::arch::aarch64::*;
        self.pack(|x| unsafe { vcltq_u8(vsubq_u8(x, vdupq_n_u8(b'0')), vdupq_n_u8(10)) })
    }

    /// A compare per byte as a mask: byte i weighed by bit i % 8, then
    /// pairwise adds pack the 64 compares into 64 bits.
    #[inline(always)]
    fn pack(&self, f: impl Fn(std::arch::aarch64::uint8x16_t) -> std::arch::aarch64::uint8x16_t) -> u64 {
        use std::arch::aarch64::*;
        const W: [u8; 16] = [1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128];
        unsafe {
            let weight = vld1q_u8(W.as_ptr());
            let m = |i: usize| vandq_u8(f(self.v[i]), weight);
            let s = vpaddq_u8(vpaddq_u8(m(0), m(1)), vpaddq_u8(m(2), m(3)));
            vgetq_lane_u64(vreinterpretq_u64_u8(vpaddq_u8(s, s)), 0) & self.valid
        }
    }
}

/// `Folded` without NEON: the same masks, a byte at a time.
#[cfg(not(target_arch = "aarch64"))]
struct Folded {
    b: [u8; 64],
    valid: u64,
}

#[cfg(not(target_arch = "aarch64"))]
impl Folded {
    fn new(src: &[u8; 64], len: usize) -> Folded {
        Folded { b: src.map(fold), valid: u64::MAX.checked_shr(64 - len as u32).unwrap_or(0) }
    }
    fn mask(&self, f: impl Fn(u8) -> bool) -> u64 {
        self.b.iter().enumerate().fold(0, |m, (i, &b)| m | (f(b) as u64) << i) & self.valid
    }
    fn places(&self, c: u8) -> u64 {
        self.mask(|b| b == c)
    }
    fn digits(&self) -> u64 {
        self.mask(|b| b.is_ascii_digit())
    }
}

/// `fuzzy_score_capped` past the prefix test, for a name of at most 64
/// bytes starting `src`: each query byte's places in the name as one
/// 64-bit mask (`Folded`) stand in for memchr's scans, which cost several
/// times more per name tried.
#[cfg(target_arch = "aarch64")]
fn fuzzy_masked(name: &[u8], src: &[u8; 64], q: &[u8], cap: i32) -> Option<i32> {
    let f = Folded::new(src, name.len());
    let mut masks = [0u64; 32];
    let (mut end, mut from) = (0, 0);
    for i in 0..q.len() {
        let c = q[i];
        let m = if let Some(prev) = q[..i].iter().rposition(|&x| x == c) { masks[prev] } else { f.places(c) };
        masks[i] = m;
        let x = if from < 64 { m >> from << from } else { 0 };
        if x == 0 {
            return None;
        }
        end = x.trailing_zeros() as usize;
        from = end + 1;
    }
    let next = |k: usize, from: usize, to: usize| {
        let x = masks[k] >> from << from & u64::MAX >> (63 - to);
        (x != 0).then(|| x.trailing_zeros() as usize)
    };
    let prev = |k: usize, to: usize| {
        let x = masks[k] & u64::MAX.checked_shr(64 - to as u32).unwrap_or(0);
        (x != 0).then(|| 63 - x.leading_zeros() as usize)
    };
    fuzzy_from(name, q, cap, end, next, prev)
}

/// The rest of `fuzzy_score_capped` once the leftmost-ending match ends at
/// `end`: `next(k, from, to)` finds query byte k's first place in
/// from..=to, `prev(k, to)` its last one before `to`.
#[inline(always)]
fn fuzzy_from(
    name: &[u8],
    q: &[u8],
    cap: i32,
    end: usize,
    next: impl Fn(usize, usize, usize) -> Option<usize>,
    prev: impl Fn(usize, usize) -> Option<usize>,
) -> Option<i32> {
    if q.len() == 1 {
        return Some(single_score(name, end, cap));
    }
    // Shrink from the right: the latest start that still ends at `end`.
    let mut start = end + 1;
    for k in (0..q.len()).rev() {
        start = prev(k, start)?;
    }
    // Score the greedy match from `start`, jumping between matched bytes:
    // each gap costs GAP_START then GAP_EXT per byte, a run of consecutive
    // matches carries its strongest boundary bonus along.
    let mut score = 0;
    let (mut at, mut first_bonus) = (start, 0);
    for k in 0..q.len() {
        let mut run = false;
        if k > 0 {
            let last = at;
            at = next(k, last + 1, end)?;
            run = at == last + 1;
            if !run {
                score += GAP_START + (at - last - 2) as i32 * GAP_EXT;
            }
        }
        let prev = if at == 0 { Class::Delim } else { class(name[at - 1]) };
        let mut b = bonus(prev, class(name[at]));
        if run {
            if b >= BONUS_BOUNDARY && b > first_bonus {
                first_bonus = b;
            }
            b = b.max(first_bonus).max(BONUS_CONSEC);
        } else {
            first_bonus = b;
        }
        score += SCORE_MATCH + if k == 0 { b * 2 } else { b };
    }
    // Whole-name and stem matches are what people mean most of the time. A
    // leading dot doesn't count: "zshrc" means ~/.zshrc. A stem match is
    // as good as a whole one, its length the stem's: "powercap" means
    // powercap.rst as much as a folder powercap (files go first on ties,
    // see `entry_key`).
    let off = (name.len() > 1 && name[0] == b'.') as usize;
    let at_stem = || end + 1 == name.iter().rposition(|&b| b == b'.').filter(|&p| p > off).unwrap_or(name.len());
    let (placed, len) = if start != off || end + 1 - start != q.len() {
        (0, name.len())
    } else if end + 1 == name.len() {
        (100 + DOT_WHOLE * off as i32, end + 1)
    } else if at_stem() {
        (100, end + 1)
    } else {
        (30, name.len())
    };
    Some(score + placed.min(cap) - (len as i32).min(80) / 3)
}

/// `fuzzy_score_capped` of a name that starts with the query (past a
/// leading dot, unless the query starts with one): the match is the prefix,
/// so the score comes from one pass over it. None if the name does not.
#[inline]
fn prefix_score(name: &[u8], q: &[u8], cap: i32) -> Option<i32> {
    let off = (name.len() > 1 && name[0] == b'.') as usize;
    let end = off + q.len();
    if (off == 1 && q[0] == b'.') || name.len() < end || !name[off..end].iter().zip(q).all(|(&a, &b)| fold(a) == b) {
        return None;
    }
    // The first byte follows a delimiter (or nothing); each next one runs on
    // from the one before it.
    let mut first = bonus(Class::Delim, class(name[off]));
    let mut score = SCORE_MATCH + first * 2;
    for i in off + 1..end {
        let b = bonus(class(name[i - 1]), class(name[i]));
        if b >= BONUS_BOUNDARY && b > first {
            first = b;
        }
        score += SCORE_MATCH + b.max(first).max(BONUS_CONSEC);
    }
    let (placed, len) = if end == name.len() {
        (100 + DOT_WHOLE * off as i32, end)
    } else if name[end] == b'.' && !name[end + 1..].contains(&b'.') {
        (100, end)
    } else {
        (30, name.len())
    };
    Some(score + placed.min(cap) - (len as i32).min(80) / 3)
}

/// First byte of `s` that folds to `c` (an already-lowercased query byte).
#[inline(always)]
fn find_folded(s: &[u8], c: u8) -> Option<usize> {
    if c.is_ascii_lowercase() { memchr::memchr2(c, c - 32, s) } else { memchr::memchr(c, s) }
}

/// Last byte of `s` that folds to `c`.
#[inline(always)]
fn rfind_folded(s: &[u8], c: u8) -> Option<usize> {
    if c.is_ascii_lowercase() { memchr::memrchr2(c, c - 32, s) } else { memchr::memrchr(c, s) }
}

/// `fuzzy_score` for a one-byte query matched at `i`: the general scoring
/// loop collapses to one step.
#[inline]
fn single_score(name: &[u8], i: usize, cap: i32) -> i32 {
    let prev = if i == 0 { Class::Delim } else { class(name[i - 1]) };
    let mut score = SCORE_MATCH + bonus(prev, class(name[i])) * 2;
    let off = (name.len() > 1 && name[0] == b'.') as usize;
    let mut len = name.len();
    if i == off {
        let stem = name.iter().rposition(|&b| b == b'.').filter(|&p| p > off).unwrap_or(name.len());
        let whole = i + 1 == name.len() || i + 1 == stem;
        score += cap.min(if i + 1 == name.len() {
            100 + DOT_WHOLE * off as i32
        } else if whole {
            100
        } else {
            30
        });
        if whole {
            len = i + 1;
        }
    }
    score - (len as i32).min(80) / 3
}

/// Best score for `q` read with one typo (see `one_edit_prefix`) at the
/// start of `name` or of a space-separated word in it: scored as if the
/// right letters had been typed, minus TYPO_COST, and never placed above a
/// prefix: "manif" is "manifest" being typed, not a typo of "manic".
/// `spaced` is false if the name has no space. Other word starts (`_`, `-`,
/// camelCase) would cost a scan of every name per query, ~10x the price.
fn typo_score(name: &[u8], wide: Wide, spaced: bool, q: &[u8]) -> Option<i32> {
    let mut best = typo_at(name, wide, (name.len() > 1 && name[0] == b'.') as usize, q);
    if spaced {
        for sp in memchr::memchr_iter(b' ', name) {
            best = best.max(typo_at(name, wide, sp + 1, q));
        }
    }
    best
}

fn typo_at(name: &[u8], wide: Wide, s: usize, q: &[u8]) -> Option<i32> {
    if name.get(s).is_none_or(|&b| fold(b) != q[0]) {
        return None;
    }
    let mut fixed = [0u8; 128];
    let fixed = fixed.get_mut(..one_edit_prefix(&name[s..], q)?)?;
    for (f, &b) in fixed.iter_mut().zip(&name[s..]) {
        *f = fold(b);
    }
    Some(fuzzy_score_capped(name, wide, fixed, 30)? - TYPO_COST)
}

/// How long a prefix of `w` the query `q` spells with exactly one edit (a
/// wrong, extra, missing or swapped letter), if it does. Digits are never
/// edited: "hat_18" is another file than "hat_98", not a typo of it.
fn one_edit_prefix(w: &[u8], q: &[u8]) -> Option<usize> {
    let starts = |w: &[u8], q: &[u8]| w.len() >= q.len() && w.iter().zip(q).all(|(&a, &b)| fold(a) == b);
    // The first difference; none means `q` is a clean prefix, not a typo.
    let i = (0..q.len()).find(|&i| i >= w.len() || fold(w[i]) != q[i])?;
    if q[i].is_ascii_digit() || w.get(i).is_some_and(u8::is_ascii_digit) {
        return None;
    }
    let rest = &q[i + 1..];
    let after = w.get(i + 1..).unwrap_or_default();
    if i + 1 < q.len() && i + 1 < w.len() && fold(w[i]) == q[i + 1] && fold(w[i + 1]) == q[i] && starts(&w[i + 2..], &q[i + 2..]) {
        return Some(q.len());
    }
    if i < w.len() && starts(after, rest) {
        return Some(q.len());
    }
    if starts(&w[i..], rest) {
        return Some(q.len() - 1);
    }
    (i < w.len() && starts(after, &q[i..])).then_some(q.len() + 1)
}

/// `typo_score` for a deep token (`Token::deep`): at most `k` typos (see
/// `edits`), the first letter's too.
fn deep_typo_score(name: &[u8], wide: Wide, q: &[u8], k: u32) -> Option<i32> {
    if q.len() > 64 {
        return None;
    }
    // The first 63 bytes, so that every end of a match is a bit.
    let n = name.len().min(63);
    let f = match wide {
        Some(w) => Folded::new(w, n),
        None => {
            let mut buf = [0u8; 64];
            buf[..n].copy_from_slice(&name[..n]);
            Folded::new(&buf, n)
        }
    };
    let off = (name.len() > 1 && name[0] == b'.') as usize;
    let starts = (1u64 << off) | f.places(b' ') << 1;
    // The fewest edits from any word start, then the earliest start. Most
    // names fail whatever the edits touch: digits are told apart after.
    let best = |editable: u64| {
        // The set bits only: a long name would take 64 tests.
        let mut b = starts;
        let words = std::iter::from_fn(|| {
            let s = b.trailing_zeros() as usize;
            b &= b.wrapping_sub(1);
            (s < 64).then_some(s)
        });
        words.filter_map(|s| Some((edits(&f, q, 1 << s, editable, n, k)?, s))).min_by_key(|&((d, _), s)| (d, s))
    };
    let mut found = best(f.valid)?;
    let digits = f.digits();
    if digits != 0 {
        found = best(f.valid & !digits)?;
    }
    let ((d, e), s) = found;
    let mut fixed = [0u8; 64];
    let fixed = &mut fixed[..e - s];
    for (x, &b) in fixed.iter_mut().zip(&name[s..]) {
        *x = fold(b);
    }
    Some(fuzzy_score_capped(name, wide, fixed, 30)? - TYPO_COST * d as i32)
}

/// The fewest edits (1 to `k`, none if the query is spelled right) that
/// make the query spell a part of the name starting where `start` has its
/// bit, and where the shortest such part ends. Bit p of a state is "the
/// query so far spells the name up to position p": each query byte moves
/// every state on at once, for each number of edits so far
/// (Damerau-Levenshtein, a swap of neighbors one edit). `editable` holds
/// the name's bytes an edit may touch (not digits: "hat_18" is another file
/// than "hat_98", not a typo of it), `n` its length. Each query byte's
/// places in the name are found as the search gets to it: most names fail
/// within a few bytes.
fn edits(f: &Folded, q: &[u8], start: u64, editable: u64, n: usize, k: u32) -> Option<(u32, usize)> {
    let k = k as usize;
    let ends = u64::MAX >> (63 - n);
    // Edits so far 0..=k: up to the last byte, and the one before it.
    let (mut cur, mut prev) = ([0u64; 3], [0u64; 3]);
    cur[0] = start;
    for d in 1..=k {
        // Letters missing from the start of the word.
        cur[d] = cur[d - 1] | (cur[d - 1] & editable) << 1;
    }
    let mut last = 0;
    for (i, &c) in q.iter().enumerate() {
        let (mut next, here) = ([0u64; 3], f.places(c));
        let swap = i > 0 && q[i - 1] != c && !q[i - 1].is_ascii_digit();
        let before = if swap { last } else { 0 };
        last = here;
        for d in 0..=k {
            let mut x = (cur[d] & here) << 1;
            if d > 0 {
                if !c.is_ascii_digit() {
                    // Wrong letter, extra letter, swapped neighbors.
                    x |= (cur[d - 1] & editable) << 1 | cur[d - 1];
                    x |= ((prev[d - 1] & here) << 1 & before) << 1;
                }
                // A letter missing.
                x |= (next[d - 1] & editable) << 1;
            }
            next[d] = x & ends;
        }
        if next[k] == 0 {
            return None;
        }
        (prev, cur) = (cur, next);
    }
    if cur[0] != 0 {
        return None;
    }
    let d = (1..=k).find(|&d| cur[d] != 0)?;
    Some((d as u32, cur[d].trailing_zeros() as usize))
}

/// Does `q`, one word, spell `name` as an abbreviation of two or more of
/// its words ("regcapserfac" for RegionalCapabilitiesServiceFactory): runs
/// of two chars or more, each one starting a word (as `bonus` sees it).
fn abbreviates(name: &[u8], q: &[u8]) -> bool {
    if q.iter().any(|&b| is_delim(b)) {
        return false;
    }
    let starts = |i: usize| i == 0 || bonus(class(name[i - 1]), class(name[i])) > 0;
    let (mut at, mut runs, mut run) = (0, 0, 0);
    for &c in q {
        if run > 0 && name.get(at).is_some_and(|&b| fold(b) == c) {
            (at, run) = (at + 1, run + 1);
            continue;
        }
        let Some(i) = (at..name.len()).find(|&i| starts(i) && fold(name[i]) == c) else { return false };
        if run == 1 {
            return false;
        }
        (at, run, runs) = (i + 1, 1, runs + 1);
    }
    run > 1 && runs > 1
}

/// Score a token against a name, and whether only a typo match fits. `may` is
/// what the name's mask leaves possible (all true when unknown): it only
/// skips work.
#[inline]
pub(super) fn token_score(name: &[u8], wide: Wide, may: May, t: &Token) -> Option<(i32, bool)> {
    let clean = if may.0 { fuzzy_score_capped(name, wide, &t.text, FULL) } else { None };
    // A typo match scores at most 24 per char + 8, with up to one
    // char more per edit, a placement of 30, less TYPO_COST per edit.
    let best_typo = 24 * t.text.len() as i32 + 2 - (name.len() as i32).min(80) / 3;
    if t.edits == 0 || !may.1 || clean.is_some_and(|c| c >= best_typo) {
        return clean.map(|c| (c, false));
    }
    let typo = if t.deep { deep_typo_score(name, wide, &t.text, t.edits) } else { typo_score(name, wide, may.2, &t.text) };
    clean.max(typo).map(|s| (s, clean.is_none()))
}

/// Whether `name` holds the token as typed from a word start on (all
/// its chars in a row: 23 per char and 7 more at least, as scored), with
/// typos keeping the first letter, or as an abbreviation of it.
pub(super) fn well_found(name: &[u8], t: &Token) -> bool {
    let row = 23 * t.text.len() as i32 + 7;
    fuzzy_score_capped(name, None, &t.text, FULL).is_some_and(|s| s + (name.len() as i32).min(80) / 3 >= row)
        || typo_score(name, None, true, &t.text).is_some()
        || abbreviates(name, &t.text)
        || at_word(name, &t.text)
}

/// Several words that spell a name (`fido device discovery`,
/// `fido_device_discovery.cc` or `FidoDeviceDiscovery.java`): its stem or
/// whole name, delimiters left out, is the words run together (`joined`).
/// They score as one word matching it whole would.
pub(super) fn spelled(name: &[u8], joined: &[u8]) -> i32 {
    let off = (name.len() > 1 && name[0] == b'.') as usize;
    let stem = name.iter().rposition(|&b| b == b'.').filter(|&p| p > off).unwrap_or(name.len());
    let squash = |s: &[u8]| s.iter().filter(|&&b| !is_delim(b)).map(|&b| fold(b)).eq(joined.iter().copied());
    if squash(&name[off..]) || squash(&name[off..stem]) { 100 } else { 0 }
}

pub(super) fn is_delim(b: u8) -> bool {
    matches!(b, b'_' | b'-' | b'.' | b' ')
}

/// Does `name` hold `q` as typed from a word start (ASCII case aside)? What
/// `fuzzy_score`'s per-char bonuses can't tell of ".gitkeep" for ".gitkeep"
/// (a leading dot takes no word bonus) or of a word in another script.
pub(super) fn at_word(name: &[u8], q: &[u8]) -> bool {
    !q.is_empty() && name.windows(q.len()).enumerate().any(|(i, w)| (i == 0 || is_delim(name[i - 1])) && w.iter().zip(q).all(|(&a, &b)| fold(a) == b))
}

/// Which character classes a name contains. A query token can only match a
/// name whose mask is a superset of the token's mask, which rejects most of
/// the disk with one AND per entry.
fn char_mask(s: &[u8]) -> u64 {
    s.iter().fold(0, |m, &b| m | char_bit(b))
}

/// A name's mask: `char_mask`, plus in the spare high bits a hash of the
/// first byte of the name (past a leading dot) and of each space-separated
/// word: where a typo match may start (`query::typo_score`), so a search
/// rejects every other name without reading it.
pub(super) fn name_mask(s: &[u8]) -> u64 {
    let off = (s.len() > 1 && s[0] == b'.') as usize;
    let starts = s.get(off).into_iter().chain(s.windows(2).filter(|w| w[0] == b' ').map(|w| &w[1]));
    starts.fold(char_mask(s), |m, &b| m | start_bit(b))
}

/// The `name_mask` bit for a word starting with `b` (bits 41..64).
#[inline]
fn start_bit(b: u8) -> u64 {
    1 << (CLASSES + start_hash(b))
}

#[inline]
fn start_hash(b: u8) -> usize {
    (b.to_ascii_lowercase() % 23) as usize
}

/// Char classes (`char_bit`).
const CLASSES: usize = 41;

#[inline]
fn char_bit(b: u8) -> u64 {
    match b {
        b'a'..=b'z' => 1 << (b - b'a'),
        b'A'..=b'Z' => 1 << (b - b'A'),
        b'0'..=b'9' => 1 << (26 + b - b'0'),
        b'.' => 1 << 36,
        b'-' | b'_' => 1 << 37,
        b' ' => 1 << 38,
        0x80.. => 1 << 39,
        _ => 1 << 40,
    }
}
