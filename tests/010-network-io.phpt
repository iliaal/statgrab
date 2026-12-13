--TEST--
sg_network_stats: per-interface I/O counters keyed by ifname
--EXTENSIONS--
statgrab
--FILE--
<?php
function fail(string $msg): void { fwrite(STDERR, "FAIL: $msg\n"); exit(1); }
$fields = ['sent', 'received', 'packets_received', 'packets_transmitted',
           'receive_errors', 'transmit_errors', 'collisions', 'time_frame'];
$sg = new Statgrab();
$held = [];
foreach (['sg_network_stats', 'sg_network_stats_diff',
          fn() => $sg->network(), fn() => $sg->network(true)] as $call) {
    $rows = $call();
    if (!is_array($rows)) {
        fail("network stats not array");
    }
    foreach ($rows as $row) {
        if (array_keys($row) !== $fields) {
            fail("network field order changed");
        }
        foreach ($row as $key => $value) {
            if (!is_int($value)) {
                fail("$key not int");
            }
        }
    }
    $held[] = $rows;
}
foreach (array_keys($held[0]) as $name) {
    if (!is_string($name) || $name === '') {
        fail("bad key '$name'");
    }
}
$snapshot = serialize($held);
$sg->network();
if ($snapshot !== serialize($held)) {
    fail("later poll changed retained network rows");
}
echo count($held[0]) ? "ok\n" : "no_ifaces\n";
echo "DONE\n";
?>
--EXPECTF--
%s
DONE
