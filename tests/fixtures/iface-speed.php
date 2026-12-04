<?php
$want = [
    'unknown' => [0, 1000000],
    'below'   => [4294967294, 1000000],
    'above'   => [4294967296, 1000000],
    'gigabit' => [1000, 1000000],
    'none'    => [0, 0],
];
$sg = new Statgrab();
foreach (['sg_network_iface_stats', fn() => $sg->interfaces()] as $i => $call) {
    $rows = $call();
    $got = is_array($rows)
        ? array_map(fn($r) => [$r['speed'], $r['factor']], $rows) : $rows;
    if ($got !== $want) {
        fwrite(STDERR, "FAIL: interface speed, call $i\n" . var_export($got, true) . "\n");
        exit(1);
    }
}
echo "PASS: unknown link speed reads 0; neighbouring speeds unchanged\n";
