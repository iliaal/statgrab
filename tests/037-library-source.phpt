--TEST--
Module info reports the configured libstatgrab source separately from initialization
--EXTENSIONS--
statgrab
--FILE--
<?php
ob_start();
phpinfo(INFO_MODULES);
$info = ob_get_clean();
$expected = getenv('STATGRAB_EXPECT_LIBRARY_SOURCE');
if (!preg_match('/^libstatgrab source => (bundled|external)$/m', $info, $matches)) {
    echo "missing libstatgrab source\n";
} elseif ($expected !== false && $matches[1] !== $expected) {
    echo "expected $expected, got {$matches[1]}\n";
} else {
    echo "libstatgrab source reported\n";
}
echo preg_match('/^libstatgrab => (initialized|init failed)$/m', $info)
    ? "libstatgrab initialization status reported\n"
    : "missing libstatgrab initialization status\n";
?>
--EXPECT--
libstatgrab source reported
libstatgrab initialization status reported
