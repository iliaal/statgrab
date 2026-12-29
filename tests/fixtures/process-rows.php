<?php
function check(bool $ok, string $message): void {
    if (!$ok) throw new RuntimeException($message);
}
function title(int $group): string {
    return str_pad(sprintf('service-role-%03d', $group), 1536, 'x');
}
function refcount(string $value): int {
    ob_start();
    debug_zval_dump($value);
    $dump = ob_get_clean();
    if (!preg_match('/ refcount\((\d+)\)\s*$/D', $dump, $matches)) {
        throw new RuntimeException('title has no reference count');
    }
    return (int) $matches[1];
}

$sg = new Statgrab();
foreach (['sg_process_stats', [$sg, 'processes']] as $call) {
    foreach ([3, 4, 5] as $groups) {
        putenv("STATGRAB_PROCESS_ROWS_MODE=$groups");
        $rows = $call(Statgrab::SORT_PID);
        check(count($rows) === 48, 'missing process rows');
        $expected = array_map(static fn($i) => title($i % $groups), range(0, 47));
        check(array_column($rows, 'proc_title') === $expected, 'incorrect title bytes');
        check(array_column($rows, 'pid') === range(1000, 1047), 'incorrect row order');
        $expectedRows = array_map(static fn(int $i): array => [
            'process_name' => 'worker',
            'proc_title' => title($i % $groups),
            'pid' => 1000 + $i, 'parent_pid' => 2000 + $i, 'leader_pid' => 3000 + $i,
            'session_id' => 4000 + $i, 'uid' => 5000 + $i, 'gid' => 6000 + $i,
            'euid' => 7000 + $i, 'egid' => 8000 + $i, 'size' => 9000 + $i,
            'size_in_mem' => 10000 + $i, 'start_time' => 1700000000 + $i,
            'time_spent' => 12000 + $i, 'cpu_percent' => $i + 0.25,
            'nice' => -10 + ($i % 20), 'state' => $i % 5,
            'context_switches' => 13000 + $i, 'voluntary_context_switches' => 14000 + $i,
            'involuntary_context_switches' => 15000 + $i, 'systime' => 1700001000 + $i,
        ], range(0, 47));
        check($rows === $expectedRows, 'incorrect process field values, types or order');
        unset($expectedRows);

        // Exact capacity boundary: four recurring titles share the first
        // title across 12 rows; five distinct cycling titles do not share.
        $value = $rows[0]['proc_title'];
        $full = refcount($value);
        $rows = [$rows[0]];
        $want = $groups <= 4 ? intdiv(47, $groups) : 0;
        check($full - refcount($value) === $want, "$groups-title cache boundary");
        unset($value, $rows);
    }

    putenv('STATGRAB_PROCESS_ROWS_MODE=promote');
    $rows = $call();
    check(array_column($rows, 'proc_title') === array_map('title', [0, 1, 2, 3, 0, 4, 0]), 'promotion changed values');
    $value = $rows[0]['proc_title'];
    $full = refcount($value);
    $rows = [$rows[0]];
    check($full - refcount($value) === 2, 'oldest hit was not promoted');
    unset($value, $rows);

    putenv('STATGRAB_PROCESS_ROWS_MODE=prefix');
    check(array_column($call(), 'proc_title') === ['prefix A', 'prefix B', 'prefix '], 'shorter prefix changed');

    putenv('STATGRAB_PROCESS_ROWS_MODE=edges');
    $rows = $call();
    $capped = str_repeat('c', 4095);
    $expected = ['', '', 'prefix A', 'prefix B', 'prefix ', 'prefix A', $capped, $capped];
    check(array_column($rows, 'proc_title') === $expected, 'null, empty, short prefix or UTF-8 cap changed');
    $probe = $call();
    $value = $probe[6]['proc_title'];
    $full = refcount($value);
    $probe = [$probe[6]];
    check($full - refcount($value) === 1, 'equal capped strings did not share storage');
    unset($probe, $value);
    $value = $rows[6]['proc_title'];
    $held = $rows;
    $rows[7]['proc_title'][0] = 'X';
    check($rows[6]['proc_title'] === $capped && $held[7]['proc_title'] === $capped, 'shared write escaped');
    unset($rows, $held);
    putenv('STATGRAB_PROCESS_ROWS_MODE=4');
    $later = $call();
    check($value === $capped && $later[0]['proc_title'] === title(0), 'later result changed held title');
    unset($value, $later);
}
putenv('STATGRAB_PROCESS_ROWS_MODE');
echo "PASS: process title reuse, MRU, cap and result lifetime\n";
