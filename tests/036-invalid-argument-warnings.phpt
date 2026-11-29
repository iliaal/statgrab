--TEST--
Unsupported CPU source and sort mode warn, return false and set no error details
--EXTENSIONS--
statgrab
--FILE--
<?php
$sg = new Statgrab();
$capture = function (callable $call, array $args) {
    $warnings = [];
    set_error_handler(function ($level, $message) use (&$warnings) {
        $warnings[] = [$level, $message];
        return true;
    });
    try {
        $result = $call(...$args);
    } finally {
        restore_error_handler();
    }
    return [$result, $warnings];
};

foreach (['sg_cpu_percent_usage', [$sg, 'cpu']] as $call) {
    $name = is_string($call) ? $call : 'Statgrab::cpu';
    foreach ([Statgrab::CPU_PERCENT_ENTIRE, Statgrab::CPU_PERCENT_LAST_DIFF,
              Statgrab::CPU_PERCENT_NEW_DIFF] as $source) {
        [$result, $warnings] = $capture($call, [$source]);
        if (!is_array($result) || $warnings !== []) {
            echo "FAIL: $name($source) valid source rejected\n";
        }
    }
    foreach ([-1, 3, PHP_INT_MAX, PHP_INT_MIN] as $source) {
        [$result, $warnings] = $capture($call, [$source]);
        if ($result !== false || $warnings !== [[E_WARNING,
                "$name(): invalid CPU percent source $source"]]) {
            echo "FAIL: $name($source) result or warning changed\n";
        }
        if (sg_error_details() !== false || $sg->errorDetails() !== false) {
            echo "FAIL: $name($source) set error details\n";
        }
    }
    echo "$name OK\n";
}

foreach (['sg_process_stats', [$sg, 'processes']] as $call) {
    $name = is_string($call) ? $call : 'Statgrab::processes';
    foreach ([-1, 8] as $sort) {
        [$result, $warnings] = $capture($call, [$sort, 1]);
        if ($result !== false || count($warnings) !== 1) {
            echo "FAIL: $name($sort) result or warning changed\n";
        }
        if (sg_error_details() !== false || $sg->errorDetails() !== false) {
            echo "FAIL: $name($sort) set error details\n";
        }
    }
    echo "$name OK\n";
}
?>
--EXPECT--
sg_cpu_percent_usage OK
Statgrab::cpu OK
sg_process_stats OK
Statgrab::processes OK
