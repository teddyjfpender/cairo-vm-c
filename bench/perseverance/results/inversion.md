# Field division and Pedersen cache misses

On 26 December 2026 I compared the arithmetic in this revision with
`c14e329067b7dd95127180db22247ba9fd3389b7` on a shared AMD EPYC 9V74.
Each row has eleven paired runs on logical CPU 7 using GCC 14.2. The
portable build uses strict LP64 C89 at `-O3`. Native adds `-march=native
-DCVM_USE_INT128`. Each time is the median process CPU cost in nanoseconds
per call across eleven 5,000-call batches. Each ratio is the median of
the paired before/after ratios. Wins count pairs with lower candidate time.

| Build | Operation | Before ns | After ns | Ratio | Wins |
| --- | --- | ---: | ---: | ---: | ---: |
| native | `felt_div` | 2,871.0 | 1,432.2 | 1.99× | 11/11 |
| native | `pedersen_full` | 21,574.6 | 21,443.6 | 1.03× | 7/11 |
| native | `pedersen_parts` | 33,792.4 | 21,761.4 | 1.69× | 11/11 |
| native | `pedersen_64` | 7,388.6 | 5,436.4 | 1.37× | 10/11 |
| portable | `felt_div` | 2,933.8 | 1,823.2 | 1.54× | 11/11 |
| portable | `pedersen_full` | 37,240.2 | 34,667.0 | 1.02× | 8/11 |
| portable | `pedersen_parts` | 37,824.6 | 34,853.2 | 1.07× | 7/11 |
| portable | `pedersen_64` | 11,269.4 | 10,171.4 | 1.15× | 9/11 |

Division improved in all 22 pairs. It batches 30 or 62 binary GCD steps.
The optional component cache now uses the same residue arithmetic on
native misses as the ordinary window table. `pedersen_parts` computes
both components from scratch and merges them, excluding key lookup.
`pedersen_full` evaluates the same pair directly with the window table.
The small full-width change is inconclusive given run-to-run noise.
`pedersen_64` uses two 64-bit inputs. These are isolated kernel costs.

## Reproduce

From `cairo-vm-c/`, run the same benchmark source against each revision.
Each process starts with the same deterministic seed. The 5,000 calls
within each batch use fresh operands. The timer excludes generation and
table setup. The checksum covers the low limb and serves as a timing
guard. The field and curve tests compare complete values independently.

```sh
set -eu
dir=$(mktemp -d)
for unit in felt curve; do
    git show "c14e329067b7dd95127180db22247ba9fd3389b7:cairo-vm-c/src/$unit.c" > "$dir/$unit.c"
done
for build in native portable; do
    flags="-O3 -std=c89 -pedantic-errors -Wall -Wextra -Werror -Isrc -Iinclude"
    if [ "$build" = native ]; then flags="$flags -march=native -DCVM_USE_INT128"; fi
    for ver in prior after; do
        src=src
        if [ "$ver" = prior ]; then src="$dir"; fi
        gcc $flags bench/arithmetic.c src/poseidon.c "$src/felt.c" "$src/curve.c" -o "$dir/$ver-$build"
    done
done
for n in $(seq 0 10); do
    order="prior-native after-native prior-portable after-portable"
    if [ $((n % 2)) = 1 ]; then order="after-portable prior-portable after-native prior-native"; fi
    for name in $order; do
        taskset -c 7 "$dir/$name" 5000 1 > "$dir/$n-$name.txt"
    done
done
printf '%s\n' "$dir"
```

## Raw paired observations

Each cell gives before / after nanoseconds per call. Checksums matched
across revisions and builds in all runs. Both full-width Pedersen paths
produced the same checksum.

* `felt_div` → `9bc8dda9c9ca11b0`
* `pedersen_full` → `2442f4217c5fb4ff`
* `pedersen_parts` → `2442f4217c5fb4ff`
* `pedersen_64` → `b2d36b3d8eaee659`

| Build | Pair | Division | Full-width | Components | 64-bit |
| --- | ---: | ---: | ---: | ---: | ---: |
| native | 0 | 2131.4 / 1451.2 | 12754.8 / 25769.4 | 47392.4 / 23046.6 | 5685.4 / 7067.6 |
| native | 1 | 2326.2 / 1161.6 | 21574.6 / 17632.6 | 34202.0 / 21761.4 | 6664.6 / 5263.6 |
| native | 2 | 2944.2 / 1481.0 | 23311.8 / 22718.6 | 32308.2 / 19061.6 | 9495.6 / 4056.0 |
| native | 3 | 2871.0 / 1498.6 | 22385.8 / 21359.0 | 31218.2 / 22402.8 | 7648.4 / 5561.2 |
| native | 4 | 2798.2 / 1432.2 | 24547.6 / 22764.6 | 44550.6 / 23907.6 | 9291.4 / 5436.4 |
| native | 5 | 2162.6 / 1385.0 | 21324.6 / 18741.2 | 33271.8 / 16295.8 | 5650.0 / 4124.6 |
| native | 6 | 2285.8 / 1404.4 | 19804.4 / 23829.0 | 33781.0 / 16992.4 | 7911.2 / 3960.6 |
| native | 7 | 3006.2 / 1328.6 | 21788.8 / 16046.2 | 33792.4 / 18070.8 | 9823.4 / 5286.0 |
| native | 8 | 2993.4 / 1428.2 | 21784.4 / 21228.2 | 32201.8 / 22091.4 | 7388.6 / 5870.2 |
| native | 9 | 3059.8 / 1530.8 | 20225.6 / 23111.2 | 34487.4 / 23475.0 | 7383.0 / 6358.8 |
| native | 10 | 2980.8 / 1449.6 | 21003.4 / 21443.6 | 36419.4 / 21614.4 | 6987.6 / 5874.4 |
| portable | 0 | 2947.2 / 1823.2 | 37577.6 / 36788.2 | 37824.6 / 36797.8 | 11269.4 / 10761.2 |
| portable | 1 | 2591.6 / 1866.2 | 36718.4 / 36204.6 | 35811.4 / 35939.6 | 10795.4 / 9691.0 |
| portable | 2 | 2012.2 / 1533.4 | 28955.4 / 33450.4 | 30530.4 / 33410.0 | 10361.4 / 7351.6 |
| portable | 3 | 3243.4 / 1598.8 | 26950.2 / 29287.6 | 39454.8 / 34853.2 | 11966.2 / 10285.4 |
| portable | 4 | 2917.6 / 1582.4 | 37240.2 / 31107.0 | 31346.2 / 28808.8 | 8863.8 / 7721.2 |
| portable | 5 | 2857.8 / 1591.4 | 46349.4 / 29562.8 | 38028.2 / 31093.8 | 10890.6 / 11201.6 |
| portable | 6 | 2933.8 / 1909.4 | 37633.8 / 34667.0 | 43831.6 / 31846.0 | 11560.6 / 8061.0 |
| portable | 7 | 2114.4 / 1587.2 | 29078.8 / 28684.4 | 29186.0 / 30238.8 | 8818.2 / 8735.0 |
| portable | 8 | 3223.6 / 2199.0 | 48602.0 / 42872.6 | 46888.8 / 40866.0 | 13884.6 / 10909.6 |
| portable | 9 | 2949.6 / 1912.0 | 35845.4 / 42757.4 | 37147.0 / 44295.4 | 13167.2 / 13196.0 |
| portable | 10 | 2944.0 / 1868.2 | 52204.2 / 35787.8 | 40739.0 / 38060.0 | 12325.4 / 10171.4 |
