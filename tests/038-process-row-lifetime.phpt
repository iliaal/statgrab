--TEST--
Process row keys survive later snapshots and edits to another row
--EXTENSIONS--
statgrab
--FILE--
<?php
$sg = new Statgrab();
$first = $sg->processes(Statgrab::SORT_PID, 2);
$keys = array_keys($first[0]);
$pid = $first[0]['pid'];
$other = $first[1];
unset($first[0]['proc_title']);
$first[0]['extra'] = 'only this row';
$second = sg_process_stats(Statgrab::SORT_PID, 1);
var_dump(count($first) === 2 && count($second) === 1);
var_dump($first[1] === $other);
var_dump(array_keys($first[1]) === $keys && array_keys($second[0]) === $keys);
var_dump(is_int($pid) && is_int($second[0]['pid']));
var_dump(is_string($first[1]['proc_title']) && is_string($second[0]['proc_title']));
var_dump(!array_key_exists('extra', $second[0]) && !array_key_exists('extra', $first[1]));
unset($first, $second);
$third = $sg->processes(Statgrab::SORT_PID, 1);
var_dump(array_keys($third[0]) === $keys);
?>
--EXPECT--
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
bool(true)
