--TEST--
Bundled Linux process statistics report zero resident memory for a zombie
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
$child = proc_open(['/bin/sh', '-c', 'read _'], [0 => ['pipe', 'r']], $pipes);
if (!is_resource($child)) throw new RuntimeException('Cannot start child');
$pid = proc_get_status($child)['pid'];
fclose($pipes[0]);
try {
    $deadline = microtime(true) + 10;
    do {
        $stat = file_get_contents("/proc/$pid/stat");
        $fields = explode(' ', substr($stat, strrpos($stat, ')') + 2));
        if ($fields[0] === 'Z') break;
        usleep(1000);
    } while (microtime(true) < $deadline);
    if ($fields[0] !== 'Z') throw new RuntimeException('Child did not become a zombie');
    var_dump((int)$fields[21] === 0);
    foreach ([sg_process_stats(), (new Statgrab())->processes()] as $rows) {
        $found = false;
        foreach ($rows as $row) {
            if ($row['pid'] === $pid) {
                $found = true;
                var_dump($row['state'] === Statgrab::STATE_ZOMBIE);
                var_dump($row['size_in_mem']);
            }
        }
        if (!$found) throw new RuntimeException('Zombie missing from process list');
    }
} finally {
    proc_close($child);
}
?>
--EXPECT--
bool(true)
bool(true)
int(0)
bool(true)
int(0)
