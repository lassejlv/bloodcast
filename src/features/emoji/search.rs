use std::collections::HashMap;

use crate::app::native;
use crate::app::state::State;
use crate::features::emoji::picker::parse_emoji;
use crate::search::ranking::lower;

const FILLERS: &str = " a an the i im am is are was be it its this that of for to in on at with and or my me you your we so very really just some when feel feeling want say about emoji emojis symbol symbols icon sign today now too much ";

/// Emoji people reach for most. They win over others that match equally well.
const COMMON: [&str; 16] = [
    "❤️", "👍", "😂", "🔥", "🎉", "✅", "👀", "🙏", "😍", "😊", "💀", "🚀", "😭", "👋", "💯", "✨",
];

#[derive(Debug, Clone, Default)]
pub(crate) struct Term {
    pub(crate) text: String,
    pub(crate) stem: String,
    pub(crate) names: Vec<u64>,
    pub(crate) keys: Vec<u64>,
    pub(crate) whole: bool,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Meaning {
    pub(crate) phrases: Vec<Vec<String>>,
    pub(crate) items: Vec<u64>,
}

#[derive(Debug, Clone, Default)]
pub(crate) struct Related {
    pub(crate) word: String,
    pub(crate) close: Vec<String>,
}

pub(crate) fn emoji_words(text: &str) -> Vec<String> {
    let plain = lower(text).replace('’', "'").replace(['“', '”'], " ");
    plain
        .split_ascii_whitespace()
        .map(|part| {
            let core = part.trim_matches(['!', '"', '\'', '(', ')', ',', '.', ':', '?']);
            let letter = core
                .bytes()
                .next()
                .is_some_and(|b| !b.is_ascii() || b.is_ascii_lowercase() || b.is_ascii_digit());
            if letter && core.len() >= 2 {
                core.replace('\'', "")
            } else {
                part.to_owned()
            }
        })
        .collect()
}

pub(crate) fn stem(word: &str) -> String {
    let mut root = word.to_owned();
    for ending in ["ing", "ies", "ed", "s", "e"] {
        if !root.ends_with(ending) || root.len() < ending.len() + 3 || root.ends_with("ss") {
            continue;
        }
        root.truncate(root.len() - ending.len());
        if ending == "ies" {
            root.push('y');
        }
        if ending != "s" {
            break;
        }
    }
    if let [_, _, .., a, b] = root.as_bytes()
        && a == b
        && b.is_ascii()
    {
        root.pop();
    }
    root
}

pub(crate) fn filler(word: &str) -> bool {
    FILLERS.contains(&format!(" {word} "))
}

pub(crate) fn load_emoji(s: &mut State, text: &str, meanings: &str, version: u64) {
    s.emojis = parse_emoji(text, version);
    s.terms.clear();
    s.meanings.clear();
    let mut seen = HashMap::new();
    let mut glyphs = HashMap::new();
    for (i, item) in (0..).zip(&s.emojis) {
        glyphs.insert(item.glyph.as_str(), i);
        for word in emoji_words(&item.name) {
            let at = term_at(&mut s.terms, &mut seen, &word);
            s.terms[at as usize].names.push(i);
            if !word.contains('-') {
                continue;
            }
            for piece in word.split('-').filter(|piece| piece.len() >= 2) {
                let part = term_at(&mut s.terms, &mut seen, piece);
                s.terms[part as usize].names.push(i);
            }
        }
        for word in emoji_words(&item.words) {
            let at = term_at(&mut s.terms, &mut seen, &word);
            s.terms[at as usize].keys.push(i);
        }
    }
    for term in &mut s.terms {
        term.whole = true;
    }
    for line in meanings.split('\n') {
        let parts: Vec<&str> = line.split('\t').collect();
        let &[items, phrases] = parts.as_slice() else {
            continue;
        };
        let mut entry = Meaning {
            items: items
                .split_ascii_whitespace()
                .filter_map(|glyph| glyphs.get(glyph).copied())
                .collect(),
            phrases: Vec::new(),
        };
        for phrase in phrases.split(", ") {
            let words = emoji_words(phrase);
            for word in &words {
                let at = term_at(&mut s.terms, &mut seen, word);
                if words.len() == 1 {
                    s.terms[at as usize].whole = true;
                }
            }
            entry.phrases.push(words);
        }
        s.meanings.push(entry);
    }
}

pub(crate) fn term_at(terms: &mut Vec<Term>, seen: &mut HashMap<String, u64>, word: &str) -> u64 {
    if let Some(&at) = seen.get(word) {
        return at;
    }
    let at = terms.len() as u64;
    seen.insert(word.to_owned(), at);
    terms.push(Term {
        text: word.to_owned(),
        stem: stem(word),
        ..Term::default()
    });
    at
}

pub(crate) fn known_word(s: &State, word: &str) -> bool {
    let root = stem(word);
    s.terms
        .iter()
        .any(|term| term.whole && (term.text.starts_with(word) || term.stem == root))
}

pub(crate) fn relate_emoji(s: &mut State) {
    s.related.clear();
    let mut bytes = [0; 1024];
    for word in emoji_words(&s.query) {
        if word.len() < 3 || filler(&word) || known_word(s, &word) {
            continue;
        }
        let count = native::related(word.as_bytes(), &mut bytes) as usize;
        let Some(output) = bytes.get(..count).filter(|output| !output.is_empty()) else {
            continue;
        };
        let close: Vec<String> = String::from_utf8_lossy(output)
            .split('\n')
            .filter(|item| known_word(s, item))
            .map(str::to_owned)
            .collect();
        if !close.is_empty() {
            s.related.push(Related { word, close });
        }
    }
}

pub(crate) fn close_words<'state>(s: &'state State, word: &str) -> &'state [String] {
    s.related
        .iter()
        .find(|item| item.word == word)
        .map_or(&[], |item| &item.close)
}

/// The known word that `word` most likely misspells, or `word` itself.
pub(crate) fn spelled(s: &State, word: &str) -> String {
    let first = word.bytes().next();
    if word.len() < 4
        || first.is_some_and(|b| b < b'a')
        || filler(word)
        || known_word(s, word)
        || !close_words(s, word).is_empty()
    {
        return word.to_owned();
    }
    let mut best = word;
    let mut distance = if word.len() >= 8 { 3 } else { 2 };
    let mut weight = 0;
    for term in &s.terms {
        if term.text.len() < 3 || term.text.bytes().next() != first {
            continue;
        }
        let Some(steps) = typing_distance(word, &term.text, distance) else {
            continue;
        };
        let uses = term.names.len() + term.keys.len();
        if steps < distance || weight > 0 && uses > weight {
            if steps == 3 || word.len() < 8 && steps == 2 {
                continue;
            }
            best = &term.text;
            distance = steps;
            weight = uses + 1;
        }
    }
    best.to_owned()
}

/// How many bytes to insert, delete, replace or swap with their neighbor to turn `a` into `b`,
/// or `None` when it takes more than `cap`.
fn typing_distance(a: &str, b: &str, cap: usize) -> Option<usize> {
    if a.len().abs_diff(b.len()) > cap {
        return None;
    }
    let (a, b) = (a.as_bytes(), b.as_bytes());
    let mut before = vec![0; b.len() + 1];
    let mut previous: Vec<usize> = (0..=b.len()).collect();
    let mut current = vec![0; b.len() + 1];
    for i in 1..=a.len() {
        current[0] = i;
        for j in 1..=b.len() {
            let replaced = previous[j - 1] + usize::from(a[i - 1] != b[j - 1]);
            current[j] = replaced.min(previous[j] + 1).min(current[j - 1] + 1);
            if i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] {
                current[j] = current[j].min(before[j - 2] + 1);
            }
        }
        std::mem::swap(&mut before, &mut previous);
        std::mem::swap(&mut previous, &mut current);
    }
    Some(previous[b.len()]).filter(|&steps| steps <= cap)
}

pub(crate) fn raise(points: &mut [u64], items: &[u64], score: u64) {
    for &i in items {
        let point = &mut points[i as usize];
        *point = score.max(*point);
    }
}

pub(crate) fn word_points(s: &State, word: &str, whole: bool) -> Vec<u64> {
    let mut points = vec![0; s.emojis.len()];
    let root = stem(word);
    let stems = !s
        .terms
        .iter()
        .any(|term| term.text == word && !(term.names.is_empty() && term.keys.is_empty()));
    for term in &s.terms {
        if term.text == word {
            raise(&mut points, &term.names, 800);
            raise(&mut points, &term.keys, 650);
        } else if whole {
            continue;
        } else if term.text.starts_with(word) {
            raise(&mut points, &term.names, 600);
            raise(&mut points, &term.keys, 400);
        } else if stems && term.stem == root {
            raise(&mut points, &term.names, 350);
            raise(&mut points, &term.keys, 300);
        } else if word.len() >= 3 && term.text.contains(word) {
            raise(&mut points, &term.names, 200);
        }
    }
    for (point, item) in points.iter_mut().zip(&s.emojis) {
        if *point > 0 && COMMON.contains(&item.glyph.as_str()) {
            *point += 50;
        }
    }
    for (i, close) in (0..).zip(close_words(s, word)) {
        let drop = if i > 9 { 90 } else { i * 10 };
        for term in s.terms.iter().filter(|term| term.text == *close) {
            raise(&mut points, &term.names, 390 - drop);
            raise(&mut points, &term.keys, 380 - drop);
        }
        for entry in &s.meanings {
            if entry.phrases.iter().any(|p| p.len() == 1 && p[0] == *close) {
                raise(&mut points, &entry.items, 395 - drop);
            }
        }
    }
    points
}

pub(crate) fn phrase_score(words: &[String], from: u64, phrase: &[String]) -> u64 {
    let from = from as usize;
    let Some(said) = words.get(from..from + phrase.len()) else {
        return 0;
    };
    let mut score = 900;
    for (i, (word, wanted)) in said.iter().zip(phrase).enumerate() {
        if word == wanted {
            continue;
        }
        let last = from + i + 1 == words.len();
        let typing = last && word.len() >= 3 && wanted.starts_with(word);
        if !typing && stem(word) != stem(wanted) {
            return 0;
        }
        score = 780;
    }
    score
}

pub(crate) fn search_emoji(s: &State, query: &str, filter: &str) -> Vec<u64> {
    let shortcode = query.starts_with(':') && query.ends_with(':') || query.contains('_');
    let text = if query.len() > 2 && shortcode {
        query.replace('_', " ")
    } else {
        query.to_owned()
    };
    let words: Vec<String> = emoji_words(&text)
        .iter()
        .map(|word| spelled(s, word))
        .collect();
    let has_content = words.iter().any(|word| !filler(word));
    let skippable: Vec<bool> = words
        .iter()
        .map(|word| has_content && filler(word))
        .collect();
    let mut points: Vec<Vec<u64>> = words
        .iter()
        .zip(&skippable)
        .map(|(word, &whole)| word_points(s, word, whole))
        .collect();
    for entry in &s.meanings {
        for phrase in &entry.phrases {
            for from in 0..words.len() {
                let score = phrase_score(&words, from as u64, phrase);
                if score == 0 {
                    continue;
                }
                for (rank, &at) in (0..).zip(&entry.items) {
                    for word in &mut points[from..from + phrase.len()] {
                        raise(word, &[at], score.saturating_sub(rank * 8));
                    }
                }
            }
        }
    }
    let joined = text.replace([' ', ':'], "");
    let start = format!(" {text} ");
    // Score and index of emoji that match every word, or else the best word of those that don't.
    let mut every: Vec<(u64, u64)> = Vec::new();
    let mut partial: Vec<(u64, u64, usize)> = Vec::new();
    for (at, item) in (0_u64..).zip(&s.emojis) {
        if s.filter != 0 && item.group != filter {
            continue;
        }
        let mut lowest = 1000;
        let mut matched = 0;
        let mut skipped = 0;
        let mut source = 0;
        for (i, (word, &skip)) in points.iter().zip(&skippable).enumerate() {
            let score = word[at as usize];
            if score > 0 {
                lowest = lowest.min(score);
                matched += 1;
                source = i;
            } else if skip {
                skipped += 1;
            }
        }
        if item.glyph == query || !joined.is_empty() && item.name.replace(' ', "") == joined {
            lowest = 1000;
            matched = words.len();
            skipped = 0;
        }
        if matched == 0 {
            continue;
        }
        if (lowest == 800 || lowest == 850) && item.name.starts_with(&start) {
            lowest += 20;
        }
        for used in s.settings.emoji.iter().filter(|u| u.glyph == item.glyph) {
            lowest += if used.uses > 9 { 90 } else { used.uses * 10 };
        }
        if matched + skipped == words.len() {
            every.push((lowest - skipped.min(3) as u64 * 40, at));
        } else if lowest >= 300 {
            partial.push((matched as u64 * 2000 + lowest, at, source));
        }
    }
    if every.is_empty() {
        // Take turns between the words, so one with many matches doesn't bury the others.
        partial.sort_by(|a, b| b.0.cmp(&a.0).then(a.1.cmp(&b.1)));
        let mut ranks = vec![0; words.len()];
        for (score, at, source) in partial {
            let turn: &mut u64 = &mut ranks[source];
            every.push(((score / 2000 * 10000 + 5000).saturating_sub(*turn), at));
            *turn += 1;
        }
    }
    every.sort_by(|a, b| b.0.cmp(&a.0).then(a.1.cmp(&b.1)));
    every.into_iter().map(|(_, at)| at).collect()
}
