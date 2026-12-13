# Temporal remaining failures and causes

Baseline: full run `full165.json` (2026-12-11). built-ins/Temporal **472**,
intl402/Temporal **238**; 14 tests fixed and 1 regression relative to
`full164` (the regression, `PlainYearMonth/from/reference-day-chinese`, is a
Chinese leap-month code check and is fixed in the tree after that run).

The largest groups at that point:

```
31 PlainMonthDay/from            30 Duration/round        30 Duration/total
24 PlainYearMonth/from           24 ZonedDateTime/round   20 ZonedDateTime/from
19 PlainDateTime/add             19 PlainDateTime/subtract 18 ZonedDateTime/with
16 Duration/compare              15 PlainYearMonth/with    14 PlainDate/from
14 ZonedDateTime/since           14 ZonedDateTime/until    13 PlainDateTime/since
13 PlainDateTime/until           12 PlainDateTime/from      12 PlainDateTime/toZonedDateTime
10 ZonedDateTime/add             10 ZonedDateTime/subtract 10 ZonedDateTime/toLocaleString
 9 PlainTime/from                 9 PlainYearMonth/since    9 PlainYearMonth/until
```

## Causes that are known to block whole groups

### 1. Locale data (CLDR)

`toLocaleString`/`Intl.DateTimeFormat` depend on CLDR month names, era names,
day periods and date/time skeletons. The VM has no CLDR tables, so every case
that compares formatted text (rather than resolved options) fails regardless
of the Temporal arithmetic. Affected: `*/toLocaleString`, `intl402/*` formatting
tests. A fix needs generated month/era/pattern data, not arithmetic changes.

### 2. Duration fields beyond signed 64-bit

Duration fields are stored in `big` (signed 64-bit) in `Dur`. `IsValidDuration`
permits any finite integer for hours..nanoseconds as long as the total time is
below 2^53 seconds, so a legal duration can have a microsecond field above
2^63 that cannot be stored exactly. `argument-duration-precision-exact-*` and
`float64-representable-integer` tests need wider field storage.

Temporal instants themselves are exact: `epochNanoseconds` and the
ZonedDateTime/Instant constructors use wide BigInts (two base-1e18 limbs) for
values outside int64.

### 3. Static import attributes and `import defer`

Not Temporal, but two tests regressed by stricter module linking:
`language/import/import-bytes/bytes-from-js` needs `with { type: "bytes" }`
handling in the loader, and
`language/import/import-defer/errors/get-other-while-evaluating` needs static
`import defer * as` support in the compiler and linker. Both are unimplemented
features, not regressions in behaviour.

### 4. RegExp performance in the tz-validation helper

`intl402/Intl/supportedValuesOf/timeZones.js` runs
`isCanonicalizedStructurallyValidTimeZoneName` for 446 zones. The pattern
`(?:[A-Za-z_]|\.(?!\.?(?:/|$)))[A-Za-z.\-_]{0,13}` backtracks pathologically
in the current engine, so the test exceeds the timeout. The list itself is
correct (446 canonical zones, sorted, deduplicated).

## Fixes already applied in this area

- IANA primary identifiers: `gen_tz.py` emits `/lib/tzdata.links`; equality
  resolves aliases and the UTC family, while `timeZoneId` preserves the input
  spelling with tzdb case normalization.
- `Intl.supportedValuesOf("timeZone")` returns canonical zones.
- ZonedDateTime string parsing: wall time is interpreted in the bracket zone,
  `Z` preserves the exact time, numeric offsets are checked with the spec's
  minute precision for strings and exactly for property bags, ambiguous times
  match either transition side.
- Era validation (`xyz` rejected for calendars with eras, ignored for
  iso8601/chinese/dangi), `islamic` rejected as a Temporal calendar ID,
  `Etc/GMT±NN` name validation.
- PlainMonthDay reference-year selection for non-ISO calendars: pick the
  latest ISO year at or before 1972 where the month really has the requested
  day, constrain only after that, and verify the calendar round-trip and
  monthCode (including leap months).
- `relativeTo` parsing for Duration.round/total/compare accepts zoned strings
  and property bags with a time zone.

## Next groups by expected payoff

1. `Duration/round` and `Duration/total`: DST-aware day lengths (25-hour days,
   skipped days), rounding windows, and `relativeTo` option ordering.
2. `ZonedDateTime/round` and `ZonedDateTime/with`: option ordering, offset
   disambiguation combinations, and non-ISO field application.
3. `PlainYearMonth/from` and `PlainYearMonth/with`: same reference-year and
   monthCode work as PlainMonthDay, plus the day-1 reference date.
4. `PlainDateTime/add`/`subtract` and `since`/`until`: limit checks for
   results outside the representable range.
5. Non-ISO `PlainMonthDay/from` residuals: leap-month constrain fallback
   (M02L-30 -> M02-30), chinese calendar date mapping, and field validation
   order (`fields-*`).

## Duration precision family (blocked, full210)

`built-ins/Temporal/Duration/{from,add,subtract,compare,round,total}/`
`*precision-exact-numerical-values*` and `precision-exact-mathematical-values`
need mathematical (float64) duration fields: the tests use values such as
`microseconds: 4503599627370495_000000` (~4.5e21), whose nanosecond total
(~9e24) exceeds the signed 64-bit `big` used by `Dur`. The range check must be
done in doubles against 2^53 seconds, and `balance()`/`total()` must keep
float64 rounding (e.g. 9007199254740991975 ms rounds to 9007199254740992000
and must throw). Unblocking requires repacking `Dur` time fields (or a
parallel real-valued path in `tdreaddur`/`tdbalance`/`tdchkdur`) plus
real-based `CreateDateDurationRecord` checks for the `relativeTo` calendar
part (days < 2^32 after years/months/weeks normalization).
