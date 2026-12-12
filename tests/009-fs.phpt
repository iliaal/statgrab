--TEST--
sg_fs_stats: filesystems list with shape
--EXTENSIONS--
statgrab
--FILE--
<?php
$fs = sg_fs_stats();
if (!is_array($fs)) {
    echo "FAIL: not array\n";
    exit;
}
if (count($fs) === 0) {
    /* An empty mount list is valid. */
    echo "DONE\n";
    exit;
}
$keys = [
    'device_name', 'device_canonical', 'fs_type', 'mnt_point', 'device_type', 'size',
    'used', 'free', 'avail', 'total_inodes', 'used_inodes', 'free_inodes',
    'avail_inodes', 'io_size', 'block_size', 'total_blocks', 'free_blocks',
    'used_blocks', 'avail_blocks', 'systime',
];
$snapshot = serialize($fs);
$oo = (new Statgrab())->filesystems();
if (!is_array($oo) || serialize($fs) !== $snapshot) {
    echo "FAIL: second poll did not preserve the first result\n";
    exit;
}
foreach ([$fs, $oo] as $rows) {
    foreach ($rows as $record) {
        if (array_keys($record) !== $keys) {
            echo "FAIL: record keys or order changed\n";
            exit;
        }
        foreach (array_values($record) as $i => $value) {
            if ($i < 4 ? !is_string($value) : !is_int($value)) {
                echo "FAIL: wrong type for {$keys[$i]}\n";
                exit;
            }
        }
    }
}
echo "DONE\n";
?>
--EXPECT--
DONE
