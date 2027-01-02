--TEST--
Filesystem filter replacement is not committed after a queued memory-limit error
--EXTENSIONS--
statgrab
--SKIPIF--
<?php
if (!is_readable('/proc/self/maps')) die('skip requires Linux procfs');
if (!function_exists('proc_open')) die('skip proc_open unavailable');
$module = null;
foreach (file('/proc/self/maps', FILE_IGNORE_NEW_LINES) as $mapping) {
    if (preg_match('~\s(/\S+/statgrab\.so)$~', $mapping, $match)) {
        $module = $match[1];
        break;
    }
}
if ($module === null) die('skip statgrab not loaded as a shared module');
?>
--FILE--
<?php
$module = null;
foreach (file('/proc/self/maps', FILE_IGNORE_NEW_LINES) as $mapping) {
    if (preg_match('~\s(/\S+/statgrab\.so)$~', $mapping, $match)) {
        $module = $match[1];
        break;
    }
}
$env = getenv();
$env['USE_ZEND_ALLOC'] = '0';
$env['USE_TRACKED_ALLOC'] = '1';

function runChild(string $module, array $env, string $child, array $args): array {
    $command = array_merge([
        PHP_BINARY, '-n', '-d', "extension={$module}", '-d', 'memory_limit=-1',
        '-d', 'memory_hard_limit_percent=110', '-r', $child, '--',
    ], $args);
    $process = proc_open($command, [1 => ['pipe', 'w'], 2 => ['pipe', 'w']], $pipes, null, $env);
    $stdout = stream_get_contents($pipes[1]);
    $stderr = stream_get_contents($pipes[2]);
    fclose($pipes[1]);
    fclose($pipes[2]);
    return [proc_close($process), $stdout, $stderr];
}

[$rc, $out, $err] = runChild($module, $env,
    '$limit = ini_get("memory_hard_limit_percent");'
    . ' echo $limit === false ? "unsupported"'
    . ' : ($limit === "110" && memory_get_usage(true) > 0 ? "supported" : "broken");', []);
if ($rc !== 0 || !in_array($out, ['supported', 'unsupported'], true)) {
    die("FAIL: allocator capability probe (rc=$rc)\n$out$err\n");
}
$supported = $out === 'supported';

/* The input is already built. A 64 KiB native-pointer array is the only
 * allocation large enough to cross the new soft limit before the setter
 * mutates libstatgrab's global filter. The hard limit leaves room for that
 * allocation, but the engine will report the deferred fatal on return.
 * Assert the filter from shutdown, not just the exit status. */
$child = <<<'PHP'
[$_, $kind, $limited] = $argv;
$n = intdiv(65536, PHP_INT_SIZE);
if (!sg_set_valid_filesystems(['ext4', 'tmpfs'])) exit(10);
$before = sg_valid_filesystems();
$fs = array_fill(0, $n, 'xfs');
$obj = new Statgrab;
if ($limited === '1') {
    register_shutdown_function(static function () use ($before, $obj) {
        ini_set('memory_limit', '-1');
        $after = sg_valid_filesystems();
        echo "\nshutdown ", $after === $before ? "old\n" : "changed\n";
        echo $obj->setValidFilesystems(['ext4']) && $obj->validFilesystems() === ['ext4']
            ? "recovery ok\n" : "recovery bad\n";
    });
    if (ini_set('memory_limit', (string)(memory_get_usage(true) + 32768)) === false) exit(42);
}
echo "ready\n";
$r = $kind === 'method' ? $obj->setValidFilesystems($fs) : sg_set_valid_filesystems($fs);
echo $r && sg_valid_filesystems() === $fs && $obj->validFilesystems() === $fs
    ? "matched\n" : "mismatch\n";
PHP;

foreach (['function', 'method'] as $kind) {
    [$rc, $out, $err] = runChild($module, $env, $child, [$kind, '0']);
    echo $rc === 0 && $out === "ready\nmatched\n"
        ? "OK: $kind control\n" : "FAIL: $kind control (rc=$rc)\n$out$err\n";
}
if (!$supported) {
    echo "Not applicable: engine predates deferred memory-limit errors\n";
    return;
}
foreach (['function', 'method'] as $kind) {
    [$rc, $out, $err] = runChild($module, $env, $child, [$kind, '1']);
    $ok = $rc === 255 && str_contains($out, "ready\n")
        && str_contains($out . $err, 'Allowed memory size')
        && str_contains($out . $err, 'tried to allocate ' . (65536 + PHP_INT_SIZE) . ' bytes')
        && str_contains($out, "shutdown old\nrecovery ok\n")
        && !str_contains($out, "matched\n");
    echo $ok ? "OK: $kind OOM\n" : "FAIL: $kind OOM (rc=$rc)\n$out$err\n";
}
?>
--EXPECTREGEX--
OK: function control
OK: method control
(?:OK: function OOM
OK: method OOM|Not applicable: engine predates deferred memory-limit errors)
