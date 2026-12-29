<?php
$sg = new Statgrab();
$calls = [
    ['sg_diskio_stats', 'read'],
    ['sg_diskio_stats_diff', 'read'],
    [fn() => $sg->disks(), 'read'],
    [fn() => $sg->disks(true), 'read'],
    ['sg_network_stats', 'sent'],
    ['sg_network_stats_diff', 'sent'],
    [fn() => $sg->network(), 'sent'],
    [fn() => $sg->network(true), 'sent'],
    ['sg_network_iface_stats', 'speed'],
    [fn() => $sg->interfaces(), 'speed'],
];
// Collisions include normalized names, numeric fallback keys, missing/empty
// names, and an occupied fallback candidate after append-index exhaustion.
$keys = [0, 1, 2, 3, '02', 4, -1, 5, 11, PHP_INT_MAX, 'sda', 12, 13, '', 14,
    PHP_INT_MIN, 16, '-9223372036854775809', '9223372036854775808', 19,
    '+1', '-0', '00', '1 ', ' 1', '0001'];
$indices = range(0, count($keys) - 1);
$diskExpected = array_map(
    static fn(int $i): array => ['read' => $i, 'written' => 100 + $i, 'time_frame' => 200 + $i],
    $indices
);
$networkExpected = array_map(
    static fn(int $i): array => [
        'sent' => $i, 'received' => 100 + $i, 'packets_received' => 200 + $i,
        'packets_transmitted' => 300 + $i, 'receive_errors' => 400 + $i,
        'transmit_errors' => 500 + $i, 'collisions' => 600 + $i,
        'time_frame' => 700 + $i,
    ],
    $indices
);
$ifaceExpected = array_map(
    static fn(int $i): array => [
        'speed' => $i, 'factor' => 1000000 + $i, 'duplex' => $i % 3,
        'active' => $i % 2 === 0, 'systime' => 1700 + $i,
    ],
    $indices
);
$fieldRefcount = static function (string $key): int {
    ob_start();
    debug_zval_dump($key);
    $dump = ob_get_clean();
    if (!preg_match('/ refcount\((\d+)\)\s*$/D', $dump, $matches)) {
        throw new RuntimeException('Interface field name has no reference count');
    }
    return (int) $matches[1];
};
$heldIfaces = [];
$heldDisks = [];
$heldNetworks = [];
foreach ($calls as $i => [$call, $field]) {
    $rows = $call();
    if (!is_array($rows) || array_column($rows, $field) !== $indices
        || array_keys($rows) !== $keys) {
        fwrite(STDERR, "FAIL: named rows, call $i\n" . var_export($rows, true) . "\n");
        exit(1);
    }
    if ($field === 'read') {
        if (array_values($rows) !== $diskExpected) {
            throw new RuntimeException("Wrong disk field values or order in call $i");
        }
        $heldDisks[] = $rows;
    } elseif ($field === 'sent') {
        if (array_values($rows) !== $networkExpected) {
            throw new RuntimeException("Wrong network field values or order in call $i");
        }
        $heldNetworks[] = $rows;
    } else {
        if (array_values($rows) !== $ifaceExpected) {
            throw new RuntimeException("Wrong interface fields, types or order in call $i");
        }
        // The fixture owns this second result alone. Dropping the other rows
        // must release their references to the first row's field-name string.
        $probe = $call();
        $key = array_key_first($probe[0]);
        $fullRefcount = $fieldRefcount($key);
        $probe = [$probe[0]];
        if ($fieldRefcount($key) >= $fullRefcount) {
            throw new RuntimeException("Interface field names were not shared in call $i");
        }
        $heldIfaces[] = $rows;
    }
}
foreach ($heldDisks as $rows) {
    if (array_keys($rows) !== $keys || array_values($rows) !== $diskExpected) {
        throw new RuntimeException('A later poll changed a held disk result');
    }
}
foreach ($heldNetworks as $rows) {
    if (array_keys($rows) !== $keys || array_values($rows) !== $networkExpected) {
        throw new RuntimeException('A later poll changed a held network result');
    }
}
$changed = $heldIfaces[0];
$changed[0]['active'] = false;
$changed[0]['speed'] = -1;
foreach ($heldIfaces as $rows) {
    if (array_keys($rows) !== $keys || array_values($rows) !== $ifaceExpected) {
        throw new RuntimeException('A later poll or edit changed a held interface result');
    }
}
echo "PASS: all ten disk/network/interface entry points preserve named rows\n";

putenv("STATGRAB_EMPTY_FS_ROWS");
$fsExpected = array_map(
    static fn(int $i): array => [
        'device_name' => $i === 0 ? '' : '/dev/sda',
        'device_canonical' => $i === 1 ? '' : '/dev/disk/by-id/demo',
        'fs_type' => $i === 2 ? '' : 'ext4',
        'mnt_point' => $i === 3 ? '' : '/mnt/demo',
        'device_type' => 1,
        'size' => 100 + $i, 'used' => 200 + $i, 'free' => 300 + $i, 'avail' => 400 + $i,
        'total_inodes' => 500 + $i, 'used_inodes' => 600 + $i,
        'free_inodes' => 700 + $i, 'avail_inodes' => 800 + $i,
        'io_size' => 900 + $i, 'block_size' => 1000 + $i, 'total_blocks' => 1100 + $i,
        'free_blocks' => 1200 + $i, 'used_blocks' => 1300 + $i, 'avail_blocks' => 1400 + $i,
        'systime' => 1500 + $i,
    ],
    $indices
);
foreach (['sg_fs_stats', [$sg, 'filesystems']] as $call) {
    $rows = $call();
    if ($rows !== $fsExpected) {
        throw new RuntimeException('Incorrect filesystem field values, types or order');
    }
    $probe = $call();
    $key = array_key_first($probe[0]);
    $fullRefcount = $fieldRefcount($key);
    $probe = [$probe[0]];
    if ($fieldRefcount($key) >= $fullRefcount) {
        throw new RuntimeException('Filesystem field names were not shared');
    }
    putenv('STATGRAB_EMPTY_FS_ROWS=1');
    if ($call() !== [] || $rows !== $fsExpected) {
        throw new RuntimeException('Empty filesystem poll changed retained results');
    }
    putenv('STATGRAB_EMPTY_FS_ROWS');
    $probe = $call();
    $probe[0]['size'] = -1;
    if ($rows !== $fsExpected || $call() !== $fsExpected) {
        throw new RuntimeException('Filesystem row edit escaped');
    }
}
echo "PASS: filesystem rows preserve field values and retained snapshots\n";
