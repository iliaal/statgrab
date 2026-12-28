--TEST--
Bundled Linux process titles preserve arguments following single-byte and empty arguments
--EXTENSIONS--
statgrab
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') die('skip Linux /proc backend only');
if (!function_exists('proc_open') || !is_executable('/bin/sh')) die('skip needs proc_open and /bin/sh');
ob_start();
phpinfo(INFO_MODULES);
$info = ob_get_clean();
if (!preg_match('/^libstatgrab source => bundled$/m', $info)) die('skip needs bundled libstatgrab');
?>
--FILE--
<?php
$cases = [
    'single-byte' => ['x', 'after'],
    'nested single-byte' => ['worker', 'x', 'after'],
    'empty' => ['worker', '', 'after'],
    'multiple empty' => ['worker', '', '', 'after'],
    'mixed' => ['worker', 'x', '', 'after', 'y', 'z'],
    'ordinary' => ['worker', 'alpha', 'beta'],
    'final single-byte' => ['worker', 'x'],
    'trailing empty' => ['worker', '', ''],
    'bytes' => ['worker', "é", "a b", "尾"],
];
$children = [];
try {
    foreach ($cases as $label => $args) {
        $argv = array_merge(['/bin/sh', '-c', 'read _'], $args);
        $proc = proc_open($argv, [0 => ['pipe', 'r']], $pipes);
        if (!is_resource($proc)) throw new RuntimeException("Cannot spawn $label");
        $pid = proc_get_status($proc)['pid'];
        $children[$pid] = [$proc, $pipes, $label, implode(' ', $argv)];
        // A process may still be in the pre-exec PHP image when proc_open returns.
        $raw = implode("\0", $argv) . "\0";
        $deadline = microtime(true) + 10;
        do {
            if (@file_get_contents("/proc/$pid/cmdline") === $raw) break;
            usleep(1000);
        } while (microtime(true) < $deadline);
        if (@file_get_contents("/proc/$pid/cmdline") !== $raw) {
            throw new RuntimeException("Cannot verify argv for $label");
        }
        // Trailing NUL padding is not part of the displayed title.
        $children[$pid][3] = str_replace("\0", ' ', rtrim($raw, "\0"));
    }
    foreach (['procedural' => sg_process_stats(), 'OO' => (new Statgrab())->processes()] as $api => $rows) {
        $titles = array_column($rows, 'proc_title', 'pid');
        foreach ($children as $pid => [$proc, $pipes, $label, $expected]) {
            if (($titles[$pid] ?? null) !== $expected) {
                echo "$api $label: FAIL ", var_export($titles[$pid] ?? null, true), "\n";
            } else {
                echo "$api $label: OK\n";
            }
        }
    }
} finally {
    foreach ($children as [$proc, $pipes]) {
        fclose($pipes[0]);
        proc_close($proc);
    }
}
?>
--EXPECT--
procedural single-byte: OK
procedural nested single-byte: OK
procedural empty: OK
procedural multiple empty: OK
procedural mixed: OK
procedural ordinary: OK
procedural final single-byte: OK
procedural trailing empty: OK
procedural bytes: OK
OO single-byte: OK
OO nested single-byte: OK
OO empty: OK
OO multiple empty: OK
OO mixed: OK
OO ordinary: OK
OO final single-byte: OK
OO trailing empty: OK
OO bytes: OK
