--TEST--
sg_process_stats: session_id matches the Linux proc stat field with bundled libstatgrab
--EXTENSIONS--
statgrab
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') die('skip Linux /proc backend only');
/* External builds can link statically too. Only the bundled build
 * guarantees this Linux session field is parsed. */
ob_start();
phpinfo(INFO_MODULES);
$info = ob_get_clean();
if (!preg_match('/^libstatgrab source => bundled$/m', $info)) {
    die('skip needs bundled libstatgrab');
}
?>
--FILE--
<?php
$stat = file_get_contents('/proc/self/stat');
$fields = explode(' ', substr($stat, strrpos($stat, ')') + 2));
// After state, parent PID and process group. A PID namespace can expose 0.
if (!isset($fields[3]) || !preg_match('/^[0-9]+$/D', $fields[3])) {
    die("FAIL: no session ID in /proc/self/stat\n");
}

$session = (int) $fields[3];
$pid = getmypid();
$sg = new Statgrab();
for ($round = 0; $round < 3; $round++) {
    foreach ([sg_process_stats(), $sg->processes()] as $rows) {
        $ownSession = null;
        foreach ($rows as $row) {
            if ($row['pid'] === $pid) {
                $ownSession = $row['session_id'];
                break;
            }
        }
        if ($ownSession !== $session) {
            printf("FAIL: expected session %d, got %s\n", $session, var_export($ownSession, true));
        }
    }
}
echo "DONE\n";
?>
--EXPECT--
DONE
