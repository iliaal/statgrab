<?php

putenv('STATGRAB_USER_ROWS_COUNT');
$expected = [];
for ($i = 0; $i < 128; $i++) {
    $expected[] = [
        'login_name' => $i === 0 ? '' : 'inventory',
        'device' => $i === 1 ? '' : 'pts/42',
        'hostname' => $i === 2 ? '' : 'inventory.example',
        'pid' => 1000 + $i,
        'login_time' => 1700000000 + $i,
        'systime' => 1700000999 + $i,
        'record_id' => $i === 3 || $i === 4 ? '' : "N\0M",
    ];
}

$class = new Statgrab();
$procedural = sg_user_stats();
$object = $class->users();
if ($procedural !== $expected || $object !== $expected) {
    throw new RuntimeException('incorrect login rows');
}

putenv('STATGRAB_USER_ROWS_COUNT=0');
if (sg_user_stats() !== [] || $class->users() !== [] || $procedural !== $expected) {
    throw new RuntimeException('empty poll changed retained login rows');
}
putenv('STATGRAB_USER_ROWS_COUNT=1');
if (sg_user_stats() !== [$expected[0]] || $class->users() !== [$expected[0]]) {
    throw new RuntimeException('incorrect single login row');
}
putenv('STATGRAB_USER_ROWS_COUNT');
$object[0]['pid'] = 42;
if ($class->users() !== $expected || $procedural !== $expected) {
    throw new RuntimeException('login rows are not independent');
}

echo "User statistic rows OK\n";
