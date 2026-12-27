pub(crate) fn compact(text: &str, max: u64) -> String {
    let max = max as usize;
    if text.len() <= max {
        return text.trim_ascii().to_owned();
    }
    let end = text.floor_char_boundary(max);
    format!("{}…", text[..end].trim_ascii())
}

pub(crate) fn text_info(text: &str) -> String {
    let lines = text.matches('\n').count() + 1;
    let unit = if lines == 1 { "line" } else { "lines" };
    format!("{} characters  ·  {lines} {unit}", text.chars().count())
}
