//! Physical units, currencies and the quantities built from them.

use crate::features::answers::conversions::Rates;

/// Each dimension owns six bits of `dims`, holding its signed exponent.
pub(crate) const LENGTH: i64 = 1;
pub(crate) const MASS: i64 = 1 << 6;
pub(crate) const TIME: i64 = 1 << 12;
pub(crate) const STORAGE: i64 = 1 << 18;
pub(crate) const HEAT: i64 = 1 << 24;
pub(crate) const MONEY: i64 = 1 << 30;
pub(crate) const ANGLE: i64 = 1 << 36;
pub(crate) const PIXEL: i64 = 1 << 42;

const VOLUME: i64 = LENGTH * 3;
const AREA: i64 = LENGTH * 2;
const FREQUENCY: i64 = -TIME;
const FORCE: i64 = MASS + LENGTH - TIME * 2;
const ENERGY: i64 = MASS + LENGTH * 2 - TIME * 2;
const POWER: i64 = ENERGY - TIME;
const PRESSURE: i64 = MASS - LENGTH - TIME * 2;

/// One factor of a unit: `scale` converts it to the base unit of `dims`.
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct Part {
    pub(crate) symbol: String,
    pub(crate) power: i64,
    pub(crate) scale: f64,
    pub(crate) dims: i64,
}

/// A number with its unit. A plain number has no parts and zero `dims`.
#[derive(Debug, Clone, PartialEq)]
pub(crate) struct Quantity {
    pub(crate) value: f64,
    pub(crate) parts: Vec<Part>,
    pub(crate) dims: i64,
    /// Where the scale starts, for temperatures.
    pub(crate) zero: f64,
    pub(crate) percent: bool,
}

impl Default for Quantity {
    fn default() -> Self {
        Self {
            value: 1.0,
            parts: Vec::new(),
            dims: 0,
            zero: 0.0,
            percent: false,
        }
    }
}

pub(crate) fn number(value: f64) -> Quantity {
    Quantity {
        value,
        ..Quantity::default()
    }
}

fn unit(symbol: &str, scale: f64, dims: i64) -> Option<Quantity> {
    Some(Quantity {
        parts: vec![Part {
            symbol: symbol.to_owned(),
            power: 1,
            scale,
            dims,
        }],
        dims,
        ..Quantity::default()
    })
}

pub(crate) fn rate(top: &str, bottom: &str) -> Option<Quantity> {
    Some(product(&physical_unit(top)?, &physical_unit(bottom)?, -1))
}

pub(crate) fn power_of(q: &Quantity, power: i64) -> Quantity {
    let mut out = q.clone();
    out.value = q.value.powf(power as f64);
    out.dims = q.dims.saturating_mul(power);
    for part in &mut out.parts {
        part.power = part.power.saturating_mul(power);
    }
    out
}

pub(crate) fn scale_of(q: &Quantity) -> f64 {
    q.parts.iter().fold(1.0, |scale, part| {
        scale * part.scale.powf(part.power as f64)
    })
}

/// `a * b` when `sign` is 1 and `a / b` when it is -1. Units of the same kind merge into `a`'s.
pub(crate) fn product(a: &Quantity, b: &Quantity, sign: i64) -> Quantity {
    let mut out = Quantity {
        value: if sign > 0 {
            a.value * b.value
        } else {
            a.value / b.value
        },
        parts: a.parts.clone(),
        dims: a.dims.saturating_add(b.dims.saturating_mul(sign)),
        zero: if b.dims == 0 { a.zero } else { 0.0 },
        percent: false,
    };
    for part in &b.parts {
        let power = part.power.saturating_mul(sign);
        if let Some(own) = out.parts.iter_mut().find(|own| own.dims == part.dims) {
            out.value *= (part.scale / own.scale).powf(power as f64);
            own.power = own.power.saturating_add(power);
        } else {
            out.parts.push(Part {
                power,
                ..part.clone()
            });
        }
    }
    out.parts.retain(|part| part.power != 0);
    if out.dims == 0 && !out.parts.is_empty() {
        out.value *= scale_of(&out);
        out.parts.clear();
    }
    out
}

pub(crate) fn into_unit(q: &Quantity, target: &Quantity) -> Option<Quantity> {
    if q.dims != target.dims || q.dims == 0 {
        return None;
    }
    let mut out = target.clone();
    out.value = (q.value - q.zero) * scale_of(q) / scale_of(target) + target.zero;
    if q.dims == HEAT && out.value.abs() < 1.0e-12 {
        out.value = 0.0;
    }
    Some(out)
}

pub(crate) fn symbol(q: &Quantity) -> String {
    let mut top = String::new();
    let mut bottom = String::new();
    for part in &q.parts {
        let side = if part.power > 0 {
            &mut top
        } else {
            &mut bottom
        };
        if !side.is_empty() {
            side.push('·');
        }
        side.push_str(&part.symbol);
        match part.power.unsigned_abs() {
            1 => {}
            2 => side.push('²'),
            3 => side.push('³'),
            size => side.push_str(&format!("^{size}")),
        }
    }
    if bottom.is_empty() {
        return top;
    }
    let text = format!("{}/{bottom}", if top.is_empty() { "1" } else { &top });
    match text.as_str() {
        "mi/h" => "mph".to_owned(),
        "nmi/h" => "kn".to_owned(),
        "Mbit/s" => "Mbps".to_owned(),
        "Gbit/s" => "Gbps".to_owned(),
        "kbit/s" => "kbps".to_owned(),
        _ => text,
    }
}

pub(crate) fn currency(name: &str, rates: &Rates) -> Option<Quantity> {
    let upper;
    let code = match name {
        "€" | "euro" | "euros" => "EUR",
        "$" | "us$" | "dollar" | "dollars" | "us dollar" | "us dollars" | "american dollars"
        | "buck" | "bucks" => "USD",
        "kr" | "kr." | "krone" | "kroner" | "danish krone" | "danish kroner" | "danske kroner" => {
            "DKK"
        }
        "£" | "pound" | "pounds" | "sterling" | "british pound" | "british pounds" | "quid" => {
            "GBP"
        }
        "¥" | "yen" | "japanese yen" => "JPY",
        "yuan" | "rmb" | "renminbi" => "CNY",
        "franc" | "francs" | "swiss franc" | "swiss francs" => "CHF",
        "kronor" | "swedish krona" | "swedish kronor" | "svenske kroner" => "SEK",
        "norwegian krone" | "norwegian kroner" | "norske kroner" => "NOK",
        "won" | "₩" => "KRW",
        "rupee" | "rupees" | "₹" => "INR",
        "zloty" | "zł" | "zl" => "PLN",
        "lira" | "₺" => "TRY",
        "baht" => "THB",
        "shekel" | "shekels" | "₪" => "ILS",
        "reais" | "r$" => "BRL",
        "australian dollar" | "australian dollars" | "a$" => "AUD",
        "canadian dollar" | "canadian dollars" | "c$" => "CAD",
        "rupiah" => "IDR",
        _ => {
            upper = name.to_uppercase();
            upper.as_str()
        }
    };
    if code == "EUR" {
        return unit("EUR", 1.0, MONEY);
    }
    let quote = rates.quotes.iter().find(|quote| quote.code == code)?;
    unit(code, 1.0 / quote.per_euro, MONEY)
}

pub(crate) fn physical_unit(name: &str) -> Option<Quantity> {
    match name {
        "nm" | "nanometer" | "nanometers" => unit("nm", 1.0e-9, LENGTH),
        "µm" | "um" | "micron" | "microns" | "micrometer" | "micrometers" => {
            unit("µm", 1.0e-6, LENGTH)
        }
        "mm" | "millimeter" | "millimeters" | "millimetre" | "millimetres" => {
            unit("mm", 0.001, LENGTH)
        }
        "cm" | "centimeter" | "centimeters" | "centimetre" | "centimetres" => {
            unit("cm", 0.01, LENGTH)
        }
        "dm" | "decimeter" | "decimeters" => unit("dm", 0.1, LENGTH),
        "m" | "meter" | "meters" | "metre" | "metres" => unit("m", 1.0, LENGTH),
        "km" | "kms" | "kilometer" | "kilometers" | "kilometre" | "kilometres" => {
            unit("km", 1000.0, LENGTH)
        }
        "in" | "inch" | "inches" | "\"" | "”" | "tommer" => unit("in", 0.0254, LENGTH),
        "ft" | "foot" | "feet" | "'" | "fod" => unit("ft", 0.3048, LENGTH),
        "yd" | "yard" | "yards" => unit("yd", 0.9144, LENGTH),
        "mi" | "mile" | "miles" => unit("mi", 1609.344, LENGTH),
        "nmi" | "nautical mile" | "nautical miles" => unit("nmi", 1852.0, LENGTH),
        "ly" | "light year" | "light years" | "lightyear" | "lightyears" => {
            unit("ly", 9.4607304725808e15, LENGTH)
        }
        "au" | "astronomical unit" | "astronomical units" => unit("AU", 149_597_870_700.0, LENGTH),
        "mcg" | "µg" | "microgram" | "micrograms" => unit("µg", 1.0e-6, MASS),
        "mg" | "milligram" | "milligrams" => unit("mg", 0.001, MASS),
        "g" | "gram" | "grams" => unit("g", 1.0, MASS),
        "kg" | "kgs" | "kilo" | "kilos" | "kilogram" | "kilograms" => unit("kg", 1000.0, MASS),
        "t" | "ton" | "tons" | "tonne" | "tonnes" | "metric ton" | "metric tons" => {
            unit("t", 1_000_000.0, MASS)
        }
        "oz" | "ounce" | "ounces" => unit("oz", 28.349523125, MASS),
        "lb" | "lbs" | "pound" | "pounds" => unit("lb", 453.59237, MASS),
        "st" | "stone" => unit("st", 6350.29318, MASS),
        "carat" | "carats" => unit("ct", 0.2, MASS),
        "ns" | "nanosecond" | "nanoseconds" => unit("ns", 1.0e-9, TIME),
        "µs" | "microsecond" | "microseconds" => unit("µs", 1.0e-6, TIME),
        "ms" | "millisecond" | "milliseconds" => unit("ms", 0.001, TIME),
        "s" | "sec" | "secs" | "second" | "seconds" | "sekund" | "sekunder" => unit("s", 1.0, TIME),
        "min" | "mins" | "minute" | "minutes" | "minut" | "minutter" => unit("min", 60.0, TIME),
        "h" | "hr" | "hrs" | "hour" | "hours" | "timer" => unit("h", 3600.0, TIME),
        "d" | "day" | "days" | "dag" | "dage" => unit("d", 86400.0, TIME),
        "workday" | "workdays" => unit("workdays", 28800.0, TIME),
        "wk" | "week" | "weeks" | "uge" | "uger" => unit("wk", 604_800.0, TIME),
        "fortnight" | "fortnights" => unit("fortnights", 1_209_600.0, TIME),
        "month" | "months" | "mo" | "måned" | "måneder" => unit("months", 2_629_746.0, TIME),
        "yr" | "yrs" | "year" | "years" | "år" => unit("years", 31_556_952.0, TIME),
        "decade" | "decades" => unit("decades", 315_569_520.0, TIME),
        "century" | "centuries" => unit("centuries", 3_155_695_200.0, TIME),
        "b" | "byte" | "bytes" => unit("B", 1.0, STORAGE),
        "bit" | "bits" => unit("bit", 0.125, STORAGE),
        "kbit" | "kilobit" | "kilobits" => unit("kbit", 125.0, STORAGE),
        "mbit" | "megabit" | "megabits" => unit("Mbit", 1.25e5, STORAGE),
        "gbit" | "gigabit" | "gigabits" => unit("Gbit", 1.25e8, STORAGE),
        "kb" | "kilobyte" | "kilobytes" => unit("KB", 1.0e3, STORAGE),
        "mb" | "megabyte" | "megabytes" => unit("MB", 1.0e6, STORAGE),
        "gb" | "gigabyte" | "gigabytes" => unit("GB", 1.0e9, STORAGE),
        "tb" | "terabyte" | "terabytes" => unit("TB", 1.0e12, STORAGE),
        "pb" | "petabyte" | "petabytes" => unit("PB", 1.0e15, STORAGE),
        "kib" | "kibibyte" | "kibibytes" => unit("KiB", 1024.0, STORAGE),
        "mib" | "mebibyte" | "mebibytes" => unit("MiB", 1_048_576.0, STORAGE),
        "gib" | "gibibyte" | "gibibytes" => unit("GiB", 1_073_741_824.0, STORAGE),
        "tib" | "tebibyte" | "tebibytes" => unit("TiB", 1_099_511_627_776.0, STORAGE),
        "kbps" => rate("kbit", "s"),
        "mbps" => rate("mbit", "s"),
        "gbps" => rate("gbit", "s"),
        "c" | "°c" | "℃" | "celsius" | "degrees celsius" | "degrees c" | "°" | "degree"
        | "degrees" | "grader" => unit("°C", 1.0, HEAT),
        "f" | "°f" | "℉" | "fahrenheit" | "degrees fahrenheit" | "degrees f" => {
            warm("°F", 5.0 / 9.0, 32.0)
        }
        "k" | "kelvin" => warm("K", 1.0, 273.15),
        "ml" | "milliliter" | "milliliters" | "millilitre" | "millilitres" => {
            unit("mL", 1.0e-6, VOLUME)
        }
        "cl" | "centiliter" | "centiliters" => unit("cL", 1.0e-5, VOLUME),
        "dl" | "deciliter" | "deciliters" => unit("dL", 1.0e-4, VOLUME),
        "l" | "liter" | "liters" | "litre" | "litres" => unit("L", 0.001, VOLUME),
        "gal" | "gallon" | "gallons" | "us gallon" | "us gallons" => {
            unit("US gal", 0.003785411784, VOLUME)
        }
        "qt" | "quart" | "quarts" => unit("qt", 0.000946352946, VOLUME),
        "pint" | "pints" => unit("pt", 0.000473176473, VOLUME),
        "fl oz" | "fluid ounce" | "fluid ounces" => unit("fl oz", 0.0000295735295625, VOLUME),
        "cup" | "cups" | "us cup" | "us cups" => unit("US cups", 0.0002365882365, VOLUME),
        "tbsp" | "tablespoon" | "tablespoons" | "spsk" => unit("tbsp", 0.00001478676478125, VOLUME),
        "tsp" | "teaspoon" | "teaspoons" | "tsk" => unit("tsp", 0.00000492892159375, VOLUME),
        "sqm" | "square meter" | "square meters" | "square metre" | "square metres" | "kvm"
        | "kvadratmeter" => area("m"),
        "sqft" | "sq ft" | "square foot" | "square feet" => area("ft"),
        "square kilometer" | "square kilometers" | "square km" => area("km"),
        "square mile" | "square miles" => area("mi"),
        "square inch" | "square inches" => area("in"),
        "square cm" | "square centimeter" | "square centimeters" => area("cm"),
        "acre" | "acres" => unit("acres", 4046.8564224, AREA),
        "ha" | "hectare" | "hectares" | "hektar" => unit("ha", 10000.0, AREA),
        "m/s" | "mps" | "meters per second" => rate("m", "s"),
        "km/h" | "kmh" | "kph" | "kmt" | "km/t" | "kilometers per hour" => rate("km", "h"),
        "mph" | "miles per hour" => rate("mi", "h"),
        "kn" | "kt" | "knot" | "knots" => rate("nmi", "h"),
        "n" | "newton" | "newtons" => unit("N", 1000.0, FORCE),
        "j" | "joule" | "joules" => unit("J", 1000.0, ENERGY),
        "kj" | "kilojoule" | "kilojoules" => unit("kJ", 1.0e6, ENERGY),
        "cal" | "calorie" => unit("cal", 4184.0, ENERGY),
        "kcal" | "calories" | "kilocalorie" | "kilocalories" => unit("kcal", 4_184_000.0, ENERGY),
        "wh" | "watt hour" | "watt hours" => unit("Wh", 3.6e6, ENERGY),
        "kwh" | "kilowatt hour" | "kilowatt hours" => unit("kWh", 3.6e9, ENERGY),
        "w" | "watt" | "watts" => unit("W", 1000.0, POWER),
        "kw" | "kilowatt" | "kilowatts" => unit("kW", 1.0e6, POWER),
        "hp" | "horsepower" | "hestekræfter" => unit("hp", 745_699.87158227, POWER),
        "pa" | "pascal" | "pascals" => unit("Pa", 1000.0, PRESSURE),
        "hpa" => unit("hPa", 1.0e5, PRESSURE),
        "kpa" => unit("kPa", 1.0e6, PRESSURE),
        "bar" | "bars" => unit("bar", 1.0e8, PRESSURE),
        "psi" => unit("psi", 6_894_757.293168, PRESSURE),
        "atm" | "atmosphere" | "atmospheres" => unit("atm", 1.01325e8, PRESSURE),
        "hz" | "hertz" => unit("Hz", 1.0, FREQUENCY),
        "khz" => unit("kHz", 1.0e3, FREQUENCY),
        "mhz" => unit("MHz", 1.0e6, FREQUENCY),
        "ghz" => unit("GHz", 1.0e9, FREQUENCY),
        "rpm" => unit("rpm", 1.0 / 60.0, FREQUENCY),
        "deg" => unit("deg", std::f64::consts::PI / 180.0, ANGLE),
        "rad" | "radian" | "radians" => unit("rad", 1.0, ANGLE),
        "px" | "pixel" | "pixels" => unit("px", 1.0, PIXEL),
        "rem" | "em" => unit(name, 16.0, PIXEL),
        _ => None,
    }
}

fn warm(symbol: &str, scale: f64, zero: f64) -> Option<Quantity> {
    let mut q = unit(symbol, scale, HEAT)?;
    q.zero = zero;
    Some(q)
}

fn area(name: &str) -> Option<Quantity> {
    Some(power_of(&physical_unit(name)?, 2))
}

/// The spelled-out name of a unit symbol, or nothing when the symbol says enough.
pub(crate) fn unit_name(symbol: &str) -> &'static str {
    match symbol {
        "EUR" => "Euro",
        "USD" => "US Dollar",
        "DKK" => "Danish Krone",
        "GBP" => "British Pound",
        "JPY" => "Japanese Yen",
        "CNY" => "Chinese Yuan",
        "CHF" => "Swiss Franc",
        "SEK" => "Swedish Krona",
        "NOK" => "Norwegian Krone",
        "ISK" => "Icelandic Króna",
        "PLN" => "Polish Złoty",
        "CZK" => "Czech Koruna",
        "HUF" => "Hungarian Forint",
        "RON" => "Romanian Leu",
        "TRY" => "Turkish Lira",
        "AUD" => "Australian Dollar",
        "BRL" => "Brazilian Real",
        "CAD" => "Canadian Dollar",
        "HKD" => "Hong Kong Dollar",
        "IDR" => "Indonesian Rupiah",
        "ILS" => "Israeli Shekel",
        "INR" => "Indian Rupee",
        "KRW" => "South Korean Won",
        "MXN" => "Mexican Peso",
        "MYR" => "Malaysian Ringgit",
        "NZD" => "New Zealand Dollar",
        "PHP" => "Philippine Peso",
        "SGD" => "Singapore Dollar",
        "THB" => "Thai Baht",
        "ZAR" => "South African Rand",
        "mm" => "Millimeters",
        "cm" => "Centimeters",
        "m" => "Meters",
        "km" => "Kilometers",
        "in" => "Inches",
        "ft" => "Feet",
        "yd" => "Yards",
        "mi" => "Miles",
        "nmi" => "Nautical Miles",
        "ly" => "Light Years",
        "mg" => "Milligrams",
        "g" => "Grams",
        "kg" => "Kilograms",
        "t" => "Metric Tons",
        "oz" => "Ounces",
        "lb" => "Pounds",
        "st" => "Stone",
        "ms" => "Milliseconds",
        "s" => "Seconds",
        "min" => "Minutes",
        "h" => "Hours",
        "d" => "Days",
        "wk" => "Weeks",
        "months" => "Months",
        "years" => "Years",
        "workdays" => "Workdays of 8 Hours",
        "B" => "Bytes",
        "bit" => "Bits",
        "KB" => "Kilobytes",
        "MB" => "Megabytes",
        "GB" => "Gigabytes",
        "TB" => "Terabytes",
        "KiB" => "Kibibytes",
        "MiB" => "Mebibytes",
        "GiB" => "Gibibytes",
        "TiB" => "Tebibytes",
        "°C" => "Celsius",
        "°F" => "Fahrenheit",
        "K" => "Kelvin",
        "mL" => "Milliliters",
        "cL" => "Centiliters",
        "dL" => "Deciliters",
        "L" => "Liters",
        "US gal" => "US Gallons",
        "US cups" => "US Cups",
        "tbsp" => "Tablespoons",
        "tsp" => "Teaspoons",
        "m²" => "Square Meters",
        "ft²" => "Square Feet",
        "km²" => "Square Kilometers",
        "ha" => "Hectares",
        "acres" => "Acres",
        "km/h" => "Kilometers per Hour",
        "mph" => "Miles per Hour",
        "m/s" => "Meters per Second",
        "kn" => "Knots",
        "kWh" => "Kilowatt Hours",
        "kcal" => "Kilocalories",
        "kJ" => "Kilojoules",
        "W" => "Watts",
        "kW" => "Kilowatts",
        "hp" => "Horsepower",
        "Mbps" => "Megabits per Second",
        "MB/s" => "Megabytes per Second",
        "px" => "Pixels",
        "rem" => "16 px per rem",
        _ => "",
    }
}
