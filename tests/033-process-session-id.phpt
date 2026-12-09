--TEST--
sg_process_stats: session_id is zero on Linux, where libstatgrab does not parse it
--EXTENSIONS--
statgrab
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') die('skip Linux /proc backend only');
/* External builds can link statically too. Only the bundled build
 * guarantees a library with the session_id fix. */
ob_start();
phpinfo(INFO_MODULES);
$info = ob_get_clean();
if (!preg_match('/^libstatgrab source => bundled$/m', $info)) {
    die('skip needs bundled libstatgrab (sessid fix released in 0.92.2)');
}
?>
--FILE--
<?php
/* The Linux backend never reads /proc/PID/stat field 6, so every row must
 * carry the initialised value rather than leftover heap bytes. Several calls
 * let the vector reuse memory a previous call already filled. */
$bad = [];
for ($round = 0; $round < 3; $round++) {
    foreach ([sg_process_stats(), (new Statgrab())->processes()] as $rows) {
        foreach ($rows as $r) {
            if ($r['session_id'] !== 0) {
                $bad[$r['pid']] = $r['session_id'];
            }
        }
    }
}
if ($bad) {
    foreach (array_slice($bad, 0, 5, true) as $pid => $sid) {
        echo "FAIL: pid $pid session_id $sid\n";
    }
}
echo "DONE\n";
?>
--EXPECT--
DONE
