--TEST--
Unsupported CPU source warns and returns false for both APIs
--EXTENSIONS--
statgrab
--FILE--
<?php
/* Valid sources are covered by 022 and 032, the sort-mode warning by 031,
 * and error details after argument errors by tests/zts-stale-error.sh. */
$sg = new Statgrab();
foreach (['sg_cpu_percent_usage', [$sg, 'cpu']] as $call) {
    $name = is_string($call) ? $call : 'Statgrab::cpu';
    // PHP_INT_MAX is a forward guard: no current one-line mutation accepts it.
    foreach ([-1, 3, PHP_INT_MAX, PHP_INT_MIN] as $source) {
        $warnings = [];
        set_error_handler(function ($level, $message) use (&$warnings) {
            $warnings[] = [$level, $message];
            return true;
        });
        try {
            $result = $call($source);
        } finally {
            restore_error_handler();
        }
        if ($result !== false || $warnings !== [[E_WARNING,
                "$name(): invalid CPU percent source $source"]]) {
            echo "FAIL: $name($source) result or warning changed\n";
        }
    }
    echo "$name OK\n";
}
?>
--EXPECT--
sg_cpu_percent_usage OK
Statgrab::cpu OK
