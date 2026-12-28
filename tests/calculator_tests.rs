use crate::features::answers::calculator::calculate;

#[test]
fn arithmetic_respects_nesting_percentages_signs_and_precedence() {
    assert_eq!(calculate("2 + 3 * 4"), "14");
    assert_eq!(calculate("-(8 - 2) ÷ 3"), "-2");
    assert_eq!(calculate("320 × 25%"), "80");
    assert_eq!(calculate("2,5 + 0.1"), "2.6");
    assert_eq!(calculate("12 / 4 / 3"), "1");
}

#[test]
fn incomplete_input_and_names_are_not_equations() {
    assert_eq!(calculate(""), "");
    assert_eq!(calculate("2/0"), "");
    assert_eq!(calculate("1+"), "");
    assert_eq!(calculate("3 5"), "");
    assert_eq!(calculate("(7"), "");
    assert_eq!(calculate("æble"), "");
}
