<?php

putenv('STATGRAB_USER_ROWS_COUNT');
putenv('STATGRAB_USER_ROWS_MODE');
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

// Equal text comes from distinct C buffers, and the fixture rewrites every
// buffer on the next poll. Neither sharing nor caller edits may change a
// retained row or an unrelated string field.
$grouped = null;
$groupedExpected = null;
$allocations = [];
foreach (['grouped', 'login-grouped', 'host-grouped', 'unique'] as $mode) {
    putenv("STATGRAB_USER_ROWS_MODE=$mode");
    $wanted = $expected;
    for ($i = 0; $i < 128; $i++) {
        $wanted[$i]['login_name'] = $i === 0 ? '' :
            sprintf('operator-%03d', in_array($mode, ['grouped', 'login-grouped'], true) ? intdiv($i, 16) : $i);
        $wanted[$i]['device'] = $i === 1 ? '' : 'pts/' . ($i + 10);
        $wanted[$i]['hostname'] = $i === 2 ? '' :
            sprintf('bastion-%03d.example.net', in_array($mode, ['grouped', 'host-grouped'], true) ? intdiv($i, 32) : $i);
    }
    unset($rows);
    $before = memory_get_usage();
    $rows = sg_user_stats();
    $allocations[$mode] = memory_get_usage() - $before;
    $other = $class->users();
    if ($rows !== $wanted || $other !== $wanted) {
        throw new RuntimeException("incorrect $mode login rows");
    }
    if ($mode === 'grouped') {
        $grouped = $rows;
        $groupedExpected = $wanted;
        $rows[3]['login_name'][0] = 'X';
        $rows[3]['hostname'][0] = 'X';
        if ($rows[4] !== $wanted[4] || $other !== $wanted || $class->users() !== $wanted) {
            throw new RuntimeException('shared login text is not independent');
        }
    }
}
foreach (['grouped', 'login-grouped', 'host-grouped'] as $mode) {
    if ($allocations[$mode] >= $allocations['unique']) {
        throw new RuntimeException("$mode login text did not reduce retained PHP memory");
    }
}
if ($grouped !== $groupedExpected || $procedural !== $expected) {
    throw new RuntimeException('retained login rows changed after a different poll');
}
putenv('STATGRAB_USER_ROWS_MODE');

echo "User statistic rows OK\n";
