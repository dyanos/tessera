# std.dataframe

[Standard library](README.md) · [Source](../../lib/std/dataframe.csec)

Use [DataFrame](#dataframe-transformations) for eager operations and [LazyFrame](#lazyframe-methods) to optimize a plan before execution. Both accept [expressions](#building-expressions). Copies of frame structs share the same handle. The [procedural API](#procedural-io-and-lifetime) also accepts raw handles.

```tessera
import std.dataframe = pl;

def main(): Int {
    val sales = pl.readCsvString("region,amount\neast,10\nwest,20\neast,15\n");
    val totals = sales.groupBy("region").agg(pl.col("amount").sum());
    println(totals.toString());
    totals.free();
    sales.free();
    return 0;
}
```

## Reading and configuration

By default checked errors print a message and exit. Call `setRaiseErrors(false)` to inspect `isValid()` and `dfLastError()` instead. Zstandard compression requires runtime support. Check `dfZstdSupported()` before reading Zstandard pages.

| Signature | Behavior |
| --- | --- |
| `readParquet(path: String): DataFrame`<br>`readParquet(path: String, columns: String): DataFrame` | Load a flat Parquet file. Pass `"a,b"` to project columns in that order and skip nested fields. |
| `readCsv(path: String): DataFrame` | Load a CSV with a header. Empty cells become null. |
| `readCsvString(text: String): DataFrame` | Parse CSV text with a header. |
| `readNpy(path: String): DataFrame` | Load NumPy `.npy` formats 1 to 3. A vector or matrix yields `column_0`, `column_1`, etc. Structured arrays use field names. |
| `scanParquet(path: String): LazyFrame` | Plan a Parquet scan. |
| `scanCsv(path: String): LazyFrame` | Plan a CSV scan. |
| `concat(first: DataFrame, second: DataFrame): DataFrame` | Stack rows by column name. |
| `setRaiseErrors(raise: Boolean): Int` | Enable or disable exit on checked errors. |
| `setTableFormat(format: String): Int` | Choose `auto`, `ascii` or `utf8` table borders. |
| `lastScanInfo(): String` | Report row groups and columns read by the latest Parquet scan. |

## Building expressions

| Signature | Behavior |
| --- | --- |
| `col(name: String): Expr` | Reference a column by name. |
| `all(): Expr` | Expand all columns in `select`, `withColumns` or `agg`. Group keys are excluded in `agg`. |
| `lit(value: Long): Expr`<br>`lit(value: Double): Expr`<br>`lit(value: String): Expr`<br>`lit(value: Boolean): Expr` | Broadcast a constant. |
| `litNull(): Expr` | Create a null literal. |
| `len(): Expr` | Count rows, including nulls. |
| `when(condition: Expr): When` | Start a conditional expression. |

## When methods

| Signature | Behavior |
| --- | --- |
| `then(value: Expr): Then`<br>`then(value: Long): Then`<br>`then(value: Double): Then`<br>`then(value: String): Then` | Choose the result when the condition holds. |

## Then methods

| Signature | Behavior |
| --- | --- |
| `otherwise(other: Expr): Expr`<br>`otherwise(other: Long): Expr`<br>`otherwise(other: Double): Expr`<br>`otherwise(other: String): Expr` | Set the fallback in `when(test).then(value).otherwise(other)`. |
| `end(): Expr` | Use null as the fallback. |

## Expr operators and conditions

Expressions build a computation. The leftmost input supplies the default output name. Null comparisons yield null. False AND null is false and true OR null is true.

| Signature | Behavior |
| --- | --- |
| `alias(name: String): Expr` | Set the result column name. |
| `cast(dtype: String): Expr` | Convert to a target dtype such as `f64`. |
| `toString(): String` | Render the expression. |
| `operator +(right: Expr): Expr`<br>`operator +(right: Long): Expr`<br>`operator +(right: Double): Expr`<br>`operator +(right: String): Expr` | Add or concatenate. |
| `operator -(right: Expr): Expr`<br>`operator -(right: Long): Expr`<br>`operator -(right: Double): Expr` | Subtract. |
| `operator *(right: Expr): Expr`<br>`operator *(right: Long): Expr`<br>`operator *(right: Double): Expr` | Multiply. |
| `operator /(right: Expr): Expr`<br>`operator /(right: Long): Expr`<br>`operator /(right: Double): Expr` | Divide. |
| `operator %(right: Expr): Expr`<br>`operator %(right: Long): Expr` | Take the remainder. |
| `neg(): Expr` | Negate. |
| `operator ==(right: Expr): Expr`<br>`operator ==(right: Long): Expr`<br>`operator ==(right: Double): Expr`<br>`operator ==(right: String): Expr`<br>`operator ==(right: Boolean): Expr` | Test equality. |
| `operator !=(right: Expr): Expr`<br>`operator !=(right: Long): Expr`<br>`operator !=(right: Double): Expr`<br>`operator !=(right: String): Expr` | Test inequality. |
| `operator <(right: Expr): Expr`<br>`operator <(right: Long): Expr`<br>`operator <(right: Double): Expr`<br>`operator <(right: String): Expr` | Less than. |
| `operator <=(right: Expr): Expr`<br>`operator <=(right: Long): Expr`<br>`operator <=(right: Double): Expr`<br>`operator <=(right: String): Expr` | Less than or equal. |
| `operator >(right: Expr): Expr`<br>`operator >(right: Long): Expr`<br>`operator >(right: Double): Expr`<br>`operator >(right: String): Expr` | Greater than. |
| `operator >=(right: Expr): Expr`<br>`operator >=(right: Long): Expr`<br>`operator >=(right: Double): Expr`<br>`operator >=(right: String): Expr` | Greater than or equal. |
| `isBetween(low: Long, high: Long): Expr`<br>`isBetween(low: Double, high: Double): Expr` | Check an inclusive interval. |
| `operator &(right: Expr): Expr` | Logical conjunction. |
| `operator \|(right: Expr): Expr` | Logical disjunction. |
| `and(right: Expr): Expr` | Logical conjunction. |
| `or(right: Expr): Expr` | Logical disjunction. |
| `not(): Expr` | Logical negation. |
| `isNull(): Expr` | Test for null. |
| `isNotNull(): Expr` | Test for a present value. |
| `fillNull(value: Expr): Expr`<br>`fillNull(value: Long): Expr`<br>`fillNull(value: Double): Expr`<br>`fillNull(value: String): Expr` | Replace nulls. |

## Expr math and aggregation

| Signature | Behavior |
| --- | --- |
| `abs(): Expr` | Absolute value. |
| `sqrt(): Expr` | Square root. |
| `exp(): Expr` | Exponential. |
| `log(): Expr` | Natural logarithm. |
| `floor(): Expr` | Round down. |
| `ceil(): Expr` | Round up. |
| `round(decimals: Long): Expr` | Round to the requested decimal places. |
| `sum(): Expr` | Sum. |
| `mean(): Expr` | Arithmetic mean. |
| `min(): Expr` | Minimum. |
| `max(): Expr` | Maximum. |
| `count(): Expr` | Count non-null values. |
| `std(): Expr` | Standard deviation. |
| `var(): Expr` | Variance. |
| `median(): Expr` | Median. |
| `first(): Expr` | First value. |
| `last(): Expr` | Last value. |
| `nUnique(): Expr` | Count distinct values. |
| `nullCount(): Expr` | Count missing values. |
| `over(keys: String): Expr` | Broadcast a group aggregation back to each row, as in `col("amount").sum().over("region")`. |
| `str(): StrExpr` | Open string operations. |

## StrExpr methods

| Signature | Behavior |
| --- | --- |
| `contains(text: String): Expr` | Test for a substring. |
| `startsWith(text: String): Expr` | Test a prefix. |
| `endsWith(text: String): Expr` | Test a suffix. |
| `lenChars(): Expr` | Count characters. |
| `lenBytes(): Expr` | Count bytes. |
| `toUppercase(): Expr` | Convert to uppercase. |
| `toLowercase(): Expr` | Convert to lowercase. |
| `stripChars(): Expr` | Trim surrounding whitespace. |
| `replace(old: String, replacement: String): Expr` | Replace the first occurrence. |
| `replaceAll(old: String, replacement: String): Expr` | Replace every occurrence. |

## DataFrame inspection

Rows are zero-based. Check `isNull` first to distinguish missing data from the getter defaults of zero, NaN and empty text.

| Signature | Behavior |
| --- | --- |
| `height(): Long` | Row count. |
| `width(): Int` | Column count. |
| `shape(): String` | Format `(rows, columns)`. |
| `columnName(index: Int): String` | Read a zero-based column name. |
| `dtype(name: String): String` | Read `i64`, `f64`, `str` or `bool`. |
| `schema(): String` | Format names and types. |
| `hasColumn(name: String): Boolean` | Check column existence. |
| `isValid(): Boolean` | Test whether the handle is nonzero. |
| `toString(): String`<br>`toString(maxRows: Long): String` | Format up to ten rows by default. |
| `getLong(name: String, row: Long): Long` | Read an integer. |
| `getDouble(name: String, row: Long): Double` | Read a floating-point number. |
| `getString(name: String, row: Long): String` | Read text. |
| `isNull(name: String, row: Long): Boolean` | Test a cell for null. |
| `itemLong(): Long` | Read the top-left integer. |
| `itemDouble(): Double` | Read the top-left floating-point number. |
| `itemString(): String` | Read the top-left string. |

## DataFrame transformations

| Signature | Behavior |
| --- | --- |
| `select(columns: String): DataFrame`<br>`select(a: Expr): DataFrame`<br>`select(a: Expr, b: Expr): DataFrame`<br>`select(a: Expr, b: Expr, c: Expr): DataFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr): DataFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): DataFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): DataFrame` | Project named columns or expression results. |
| `withColumn(a: Expr): DataFrame` | Add or replace one column. |
| `withColumns(a: Expr): DataFrame`<br>`withColumns(a: Expr, b: Expr): DataFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr): DataFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr): DataFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): DataFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): DataFrame` | Add or replace up to six columns. |
| `drop(columns: String): DataFrame` | Remove named columns. |
| `rename(renames: String): DataFrame`<br>`rename(oldName: String, newName: String): DataFrame` | Rename columns with `old=new` pairs separated by commas or pass two names. |
| `withRowIndex(): DataFrame`<br>`withRowIndex(name: String): DataFrame` | Insert a zero-based row number named `index` by default. |
| `filter(predicate: Expr): DataFrame` | Keep rows where the predicate is true, discarding false and null. |
| `head(): DataFrame`<br>`head(count: Long): DataFrame` | Take the first rows (five by default). |
| `limit(count: Long): DataFrame` | Take the first `count` rows. |
| `tail(): DataFrame`<br>`tail(count: Long): DataFrame` | Take the last rows (five by default). |
| `slice(offset: Long, length: Long): DataFrame` | Take up to `length` rows. Negative offsets count from the end. |
| `unique(): DataFrame`<br>`unique(subset: String): DataFrame` | Keep distinct rows using all columns or a subset. |
| `dropNulls(): DataFrame`<br>`dropNulls(subset: String): DataFrame` | Discard rows with any null in the specified subset or the entire row. |
| `sort(by: String): DataFrame`<br>`sort(by: String, descending: Boolean): DataFrame`<br>`sort(by: String, descending: Boolean, nullsLast: Boolean): DataFrame`<br>`sort(by: Expr): DataFrame`<br>`sort(by: Expr, descending: Boolean): DataFrame` | Sort by expression or names such as `a,-b` (descending b). Nulls come first by default. |
| `groupBy(keys: String): GroupBy`<br>`groupBy(key: Expr): GroupBy`<br>`groupBy(a: Expr, b: Expr): GroupBy` | Group by comma-separated names or one or two expressions. |
| `join(other: DataFrame, on: String): DataFrame`<br>`join(other: DataFrame, on: String, how: String): DataFrame`<br>`join(other: DataFrame, on: String, how: String, suffix: String): DataFrame` | Match `key`, `a,b` or `leftKey=rightKey`. Modes include `inner` (default), `left`, `full`, `semi`, `anti`, `cross`. The default collision suffix is `_right`. |
| `vstack(other: DataFrame): DataFrame` | Append rows by column name. |

## DataFrame summaries and output

Each reduction returns a frame of column results. Use `itemDouble()` to extract a single numeric result.

| Signature | Behavior |
| --- | --- |
| `describe(): DataFrame` | Compute summary statistics. |
| `nullCount(): DataFrame` | Count nulls. |
| `sum(): DataFrame` | Sum. |
| `mean(): DataFrame` | Arithmetic mean. |
| `min(): DataFrame` | Minimum. |
| `max(): DataFrame` | Maximum. |
| `std(): DataFrame` | Standard deviation. |
| `median(): DataFrame` | Median. |
| `lazy(): LazyFrame` | Build a lazy query from this frame. |
| `writeParquet(path: String): Boolean` | Write uncompressed PLAIN Parquet and report success. |
| `writeCsv(path: String): Boolean` | Write CSV and report success. |
| `toCsv(): String` | Serialize to CSV text. |
| `free(): Int` | Release this frame once. All copies sharing its handle become invalid. |

## GroupBy methods

| Signature | Behavior |
| --- | --- |
| `agg(a: Expr): DataFrame`<br>`agg(a: Expr, b: Expr): DataFrame`<br>`agg(a: Expr, b: Expr, c: Expr): DataFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr): DataFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): DataFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): DataFrame` | Reduce expressions per group. |
| `len(): DataFrame` | Count rows per group. |

## LazyFrame methods

| Signature | Behavior |
| --- | --- |
| `select(columns: String): LazyFrame`<br>`select(a: Expr): LazyFrame`<br>`select(a: Expr, b: Expr): LazyFrame`<br>`select(a: Expr, b: Expr, c: Expr): LazyFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr): LazyFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): LazyFrame`<br>`select(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): LazyFrame` | Project named columns or expression results. |
| `withColumn(a: Expr): LazyFrame` | Add or replace one column. |
| `withColumns(a: Expr): LazyFrame`<br>`withColumns(a: Expr, b: Expr): LazyFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr): LazyFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr): LazyFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): LazyFrame`<br>`withColumns(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): LazyFrame` | Add or replace up to six columns. |
| `filter(predicate: Expr): LazyFrame` | Keep rows where the predicate is true, discarding false and null. |
| `groupBy(keys: String): LazyGroupBy`<br>`groupBy(key: Expr): LazyGroupBy`<br>`groupBy(a: Expr, b: Expr): LazyGroupBy` | Group by comma-separated names or one or two expressions. |
| `sort(by: String): LazyFrame`<br>`sort(by: String, descending: Boolean): LazyFrame`<br>`sort(by: String, descending: Boolean, nullsLast: Boolean): LazyFrame`<br>`sort(by: Expr): LazyFrame`<br>`sort(by: Expr, descending: Boolean): LazyFrame` | Sort by expression or names such as `a,-b` (descending b). Nulls come first by default. |
| `join(other: LazyFrame, on: String): LazyFrame`<br>`join(other: LazyFrame, on: String, how: String): LazyFrame`<br>`join(other: LazyFrame, on: String, how: String, suffix: String): LazyFrame` | Match `key`, `a,b` or `leftKey=rightKey`. Modes include `inner` (default), `left`, `full`, `semi`, `anti`, `cross`. The default collision suffix is `_right`. |
| `head(): LazyFrame`<br>`head(count: Long): LazyFrame` | Take the first rows (five by default). |
| `limit(count: Long): LazyFrame` | Take the first `count` rows. |
| `slice(offset: Long, length: Long): LazyFrame` | Take up to `length` rows. Negative offsets count from the end. |
| `unique(): LazyFrame`<br>`unique(subset: String): LazyFrame` | Keep distinct rows using all columns or a subset. |
| `drop(columns: String): LazyFrame` | Remove named columns. |
| `rename(renames: String): LazyFrame` | Rename columns with `old=new` pairs separated by commas. |
| `withRowIndex(): LazyFrame`<br>`withRowIndex(name: String): LazyFrame` | Insert a zero-based row number named `index` by default. |
| `collect(): DataFrame` | Execute the optimized plan. |
| `explain(): String`<br>`explain(optimized: Boolean): String` | Show the optimized plan by default. Pass false for the original plan. |
| `columns(): String` | List output names separated by commas without executing. |

## LazyGroupBy methods

| Signature | Behavior |
| --- | --- |
| `agg(a: Expr): LazyFrame`<br>`agg(a: Expr, b: Expr): LazyFrame`<br>`agg(a: Expr, b: Expr, c: Expr): LazyFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr): LazyFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): LazyFrame`<br>`agg(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): LazyFrame` | Reduce expressions per group. |
| `len(): LazyFrame` | Count rows per group. |

## Procedural I/O and lifetime

The procedural API uses `Long` handles. A failed frame operation returns zero. Free each successful frame with `dfFree` and release allocated string results with `dfReleaseString`, especially inside loops.

| Signature | Behavior |
| --- | --- |
| `dfReadParquet(path: String): Long` | Load a flat Parquet file. |
| `dfReadParquetColumns(path: String, columns: String): Long` | Load only selected columns in order. |
| `dfWriteParquet(frame: Long, path: String): Boolean` | Write uncompressed Parquet. |
| `dfReadCsv(path: String): Long` | Load a CSV file. |
| `dfFromCsv(text: String): Long` | Parse CSV text. |
| `dfWriteCsv(frame: Long, path: String): Boolean` | Write a CSV file. |
| `dfToCsv(frame: Long): String` | Serialize to CSV. |
| `dfReadNpy(path: String): Long` | Read a NumPy array. |
| `dfLastError(): String` | Read the last error on this thread. |
| `dfZstdSupported(): Boolean` | Test for Zstandard support. |
| `dfFree(frame: Long): Int` | Release a frame handle once. |
| `dfReleaseString(text: String): Int` | Release an allocated result string once. |

## Procedural inspection and construction

| Signature | Behavior |
| --- | --- |
| `dfRows(frame: Long): Long` | Row count. |
| `dfColumns(frame: Long): Int` | Column count. |
| `dfColumnName(frame: Long, index: Int): String` | Name at an index. |
| `dfColumnIndex(frame: Long, name: String): Int` | Column position or `-1`. |
| `dfHasColumn(frame: Long, name: String): Boolean` | Check column existence. |
| `dfColumnType(frame: Long, name: String): String` | Read the underlying type or empty text for a missing name. |
| `dfIsNull(frame: Long, name: String, row: Long): Boolean` | Check a cell for null. |
| `dfGetLong(frame: Long, name: String, row: Long): Long` | Read an integer. |
| `dfGetDouble(frame: Long, name: String, row: Long): Double` | Read a double. |
| `dfGetString(frame: Long, name: String, row: Long): String` | Read text. |
| `dfToString(frame: Long, maxRows: Int): String` | Render a bounded table. |
| `dfNew(): Long` | Allocate an empty frame. |
| `dfAddColumn(frame: Long, name: String, columnType: String): Boolean` | Add a column such as `long`, `double` or `string` with nulls for existing rows. |
| `dfAppendLong(frame: Long, name: String, value: Long): Boolean` | Append one integer to the named column. |
| `dfAppendDouble(frame: Long, name: String, value: Double): Boolean` | Append one floating-point value. |
| `dfAppendString(frame: Long, name: String, value: String): Boolean` | Append one string. |
| `dfAppendNull(frame: Long, name: String): Boolean` | Append a null cell. |

## Procedural transformations

| Signature | Behavior |
| --- | --- |
| `dfSelect(frame: Long, columns: String): Long` | Keep listed columns. |
| `dfDrop(frame: Long, columns: String): Long` | Remove listed columns. |
| `dfRename(frame: Long, oldName: String, newName: String): Long` | Rename one column. |
| `dfHead(frame: Long, count: Long): Long` | Take first rows. |
| `dfTail(frame: Long, count: Long): Long` | Take last rows. |
| `dfSlice(frame: Long, start: Long, count: Long): Long` | Take up to `length` rows. Negative offsets count from the end. |
| `dfFilter(frame: Long, name: String, op: String, value: Double): Long` | Compare numbers with `==`, `!=`, `<`, `<=`, `>` or `>=`. Nulls never match. |
| `dfFilterString(frame: Long, name: String, op: String, value: String): Long` | Compare lexicographically or use `contains`, `startswith` or `endswith`. |
| `dfDropNulls(frame: Long, columns: String): Long` | Remove rows with nulls. Empty text checks all columns. |
| `dfSort(frame: Long, keys: String): Long` | Stable sort by keys such as `a,-b` with nulls last. |
| `dfGroupBy(frame: Long, keys: String, aggregations: String): Long` | Group and reduce using `amount:sum,count`. Empty keys form a single group. Functions include count, sum, mean, min, max, std, first, last and nunique. |
| `dfJoin(left: Long, right: Long, on: String, how: String): Long` | Use inner or left join with `key` or `leftKey=rightKey`. |
| `dfCompute(frame: Long, name: String, a: String, op: String, b: String): Long` | Add or replace a column using two columns and `+`, `-`, `*` or `/`. |
| `dfComputeScalar(frame: Long, name: String, a: String, op: String, value: Double): Long` | Compute with a scalar right operand. |
| `dfConcat(first: Long, second: Long): Long` | Stack rows by name. |
| `dfValueCounts(frame: Long, name: String): Long` | Count distinct values in decreasing frequency order. |

## Procedural statistics

Numeric reductions return NaN when there is no value.

| Signature | Behavior |
| --- | --- |
| `dfSum(frame: Long, name: String): Double` | Sum. |
| `dfMean(frame: Long, name: String): Double` | Arithmetic mean. |
| `dfMin(frame: Long, name: String): Double` | Minimum. |
| `dfMax(frame: Long, name: String): Double` | Maximum. |
| `dfStd(frame: Long, name: String): Double` | Standard deviation. |
| `dfCount(frame: Long, name: String): Long` | Count non-null values. |
| `dfNullCount(frame: Long, name: String): Long` | Count null values. |

## Wrapper helpers

These functions support the wrappers. The `csec_*` external declarations bind the runtime.

| Signature | Behavior |
| --- | --- |
| `isNonZero(value: Long): Boolean` | Test for a nonzero handle. |
| `boolToInt(value: Boolean): Int` | Convert true to one and false to zero. |
| `exprList(a: Expr): Long`<br>`exprList(a: Expr, b: Expr): Long`<br>`exprList(a: Expr, b: Expr, c: Expr): Long`<br>`exprList(a: Expr, b: Expr, c: Expr, d: Expr): Long`<br>`exprList(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr): Long`<br>`exprList(a: Expr, b: Expr, c: Expr, d: Expr, e: Expr, f: Expr): Long` | Build the runtime list used by projections and aggregations. |
| `allOnes(descending: Boolean): Long` | Build a descending sort mask of minus one or zero. |
