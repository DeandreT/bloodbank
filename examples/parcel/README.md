# Parse a parcel link without host permissions

Use Blood 0.0.26. Copy `parcel.blood`, `parcel_tests.blood` and `package.blood.in` from this example into a separate directory. Keep the two `.blood` files identical for both runs. Only the dependency pins, grants and generated lock change.

`parcel.read("https://example.org/p?id=00010203-0405-4607-8809-0a0b0c0d0e0f&data=-_8")?` returns a typed UUID and the bytes `[251, 255]`. Porta parses the query, Antigen parses the identifier and Globin decodes unpadded URL-safe Base64. The example accepts either field order and rejects duplicates. It never opens the link. Use URL-safe Base64 because a literal `+` in a query decodes to a space.

## Run the same tests before and after

Use the same Bloodbank Git URL in all three `<URL>` slots. Use the full commit ID in all three `<REV>` slots, keeping the paths `libraries/antigen`, `libraries/globin` and `libraries/porta`.

1. **Before:** copy `package.blood.in` to `package.blood`. Pin `999149b605041cfd871db9f5e7b34002102363ae` and set the application and dependency grants to the **Before** column below. Run the commands below and save the lock for comparison.
2. **After:** start again from `package.blood.in`. In a Bloodbank checkout containing this example and all three 0.2.0 manifests, run `git rev-parse HEAD`. Pin that full commit at the same URL. Leave all four `caps: []` declarations as supplied. Run the same commands and review the new lock for the selected commit and all three package hashes.

| `caps` location | Before | After |
| --- | --- | --- |
| `Package` for `parcel` | `[.Random, .Clock, .Stdio, .Net]` | `[]` |
| `Dep` for `antigen` | `[.Random, .Clock]` | `[]` |
| `Dep` for `globin` | `[.Stdio]` | `[]` |
| `Dep` for `porta` | `[.Net]` | `[]` |

```sh
blood pkg lock
blood pkg fetch
blood check
blood check --frozen --read-only-store
blood test --frozen --read-only-store --engine native parcel_tests.blood
```

Both tests should pass in each run. The first checks the exact unpadded encoding `-_8` and the lowercase hyphenated identifier, changes `/draft` to `/p`, appends both form fields and reads the resulting URL back. The second checks rejected inputs. The older grants cover the dependencies' declared permissions even though this code uses only data operations.

## Move host operations into the application

Keep each dependency at `caps: []`. Grant the application only the services its adapters use.

- **Globin:** replace `globin.Stdin` and `globin.Stdout` with application layers implementing `globin.Input` and `globin.Output` as shown in Globin’s stream example. Grant `.Stdio` for standard streams. Keep the reader across calls and finish the writer to emit its tail. If `write_out` fails, check what reached the destination before retrying. Replaying an unreported prefix can duplicate output.
- **Porta:** replace `url.socket_addrs()` with the application helper `routing.socket_addrs(url)?` from Porta’s example. Grant `.Net` for `std.sys.Dns`. A domain needs resolution even when its text looks numeric. Classified IPv4 and IPv6 addresses bypass DNS.
- **Antigen:** pass explicit bytes to `v4_from`, milliseconds and bytes to `v7_from` or `Generator.next_at`, and signed nanoseconds to `Gregorian.from_unix_ns` or `Sequence.at_ns`. Replace `Sequence.random(node)` with `Sequence.new(node, seed)?` using a 14-bit seed. Grant `.Random` for entropy and `.Clock` for wall time.

For example, replace `antigen.v4()?` with `v4()?` in an application that requests only `.Random`. Put this function in the application, outside the grant-free parcel package:

```blood
pub fn v4() -> antigen.Id needs { std.sys.Random } fails { std.os.Errno } {
    let bytes = std.sys.Random.bytes(16)?
    if bytes.len() != 16 { fail std.os.Errno { code: std.os.EIO } }
    let data = [0u8; 16]
    for i in 0..16 { data[i] = bytes[i] }
    antigen.v4_from(data)
}
```

For ordered identifiers, keep one generator per stream. Reject negative Unix readings before converting to milliseconds and require exactly ten fresh random bytes before advancing the generator. The deterministic values in the tests are for examples only.
