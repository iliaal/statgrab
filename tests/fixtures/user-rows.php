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
$retained = [];
$retainedExpected = [];
$allocations = [];
foreach (['grouped', 'login-grouped', 'host-grouped', 'alternating', 'login-alternating', 'host-alternating', 'three-cycle', 'unique'] as $mode) {
    putenv("STATGRAB_USER_ROWS_MODE=$mode");
    $wanted = $expected;
    for ($i = 0; $i < 128; $i++) {
        $wanted[$i]['login_name'] = ($i === 0 || ($mode === 'alternating' && $i === 7)) ? '' :
            sprintf('operator-%03d', match ($mode) {
                'grouped', 'login-grouped' => intdiv($i, 16),
                'alternating', 'login-alternating' => $i % 2,
                'three-cycle' => $i % 3,
                default => $i,
            });
        $wanted[$i]['device'] = $i === 1 ? '' : 'pts/' . ($i + 10);
        $wanted[$i]['hostname'] = ($i === 2 || ($mode === 'alternating' && $i === 7)) ? '' :
            sprintf('bastion-%03d.example.net', match ($mode) {
                'grouped', 'host-grouped' => intdiv($i, 32),
                'alternating', 'host-alternating' => $i % 2,
                'three-cycle' => $i % 3,
                default => $i,
            });
    }
    unset($rows);
    $before = memory_get_usage();
    $rows = sg_user_stats();
    $allocations[$mode] = memory_get_usage() - $before;
    $other = $class->users();
    if ($rows !== $wanted || $other !== $wanted) {
        throw new RuntimeException("incorrect $mode login rows");
    }
    if ($mode === 'grouped' || $mode === 'alternating') {
        $retained[$mode] = $rows;
        $retainedExpected[$mode] = $wanted;
        $rows[3]['login_name'][0] = 'X';
        $rows[3]['hostname'][0] = 'X';
        $sibling = $mode === 'alternating' ? 5 : 4;
        if ($rows[$sibling] !== $wanted[$sibling] || $other !== $wanted || $class->users() !== $wanted) {
            throw new RuntimeException('shared login text is not independent');
        }
    }
}
foreach (['grouped', 'login-grouped', 'host-grouped', 'alternating', 'login-alternating', 'host-alternating'] as $mode) {
    if ($allocations[$mode] >= $allocations['unique']) {
        throw new RuntimeException("$mode login text did not reduce retained PHP memory");
    }
}
if ($retained !== $retainedExpected || $procedural !== $expected) {
    throw new RuntimeException('retained login rows changed after a different poll');
}
// The third miss must evict the least recently used entry, even after a hit.
putenv('STATGRAB_USER_ROWS_MODE=mru');
$mru = sg_user_stats();
$wanted = array_slice($expected, 0, 6);
foreach ([0, 1, 0, 2, 0, 1] as $i => $index) {
    $wanted[$i]['login_name'] = sprintf('operator-%03d', $index);
    $wanted[$i]['hostname'] = sprintf('bastion-%03d.example.net', $index);
    $wanted[$i]['device'] = $i === 1 ? '' : 'pts/' . ($i + 10);
}
if ($mru !== $wanted || $class->users() !== $wanted) {
    throw new RuntimeException('incorrect MRU login rows');
}
function stringRefs(string $value): int {
    ob_start();
    debug_zval_dump($value);
    $dump = ob_get_clean();
    if (!preg_match('/refcount\((\d+)\)/', $dump, $matches)) {
        throw new RuntimeException('unexpected refcount display');
    }
    return (int) $matches[1];
}
foreach (['login_name', 'hostname'] as $field) {
    // A at 0/2/4 is shared; B at 1 was evicted and B at 5 is a new string.
    if (stringRefs($mru[0][$field]) !== stringRefs($mru[1][$field]) + 2 ||
        stringRefs($mru[1][$field]) !== stringRefs($mru[5][$field])) {
        throw new RuntimeException("incorrect $field MRU retention");
    }
}
// A shorter prefix of cached text is not a cache hit.
putenv('STATGRAB_USER_ROWS_MODE=prefix');
$prefix = sg_user_stats();
if (count($prefix) !== 2 || $prefix[0]['login_name'] !== 'operator-extra'
    || $prefix[1]['login_name'] !== 'operator'
    || $prefix[0]['hostname'] !== 'bastion.example.net-extra'
    || $prefix[1]['hostname'] !== 'bastion.example.net'
    || $class->users() !== $prefix) {
    throw new RuntimeException('incorrect prefix login rows');
}
putenv('STATGRAB_USER_ROWS_MODE');

echo "User statistic rows OK\n";
