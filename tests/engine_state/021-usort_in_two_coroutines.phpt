--TEST--
usort() and its kin in several coroutines whose comparison functions wait
--FILE--
<?php

use function Async\{await, spawn, suspend};

function sorted(int $direction): string
{
    $compare = function ($left, $right) use ($direction) {
        suspend();

        return $direction * ($left <=> $right);
    };
    $values = [3, 1, 2, 5, 4];
    $keys = array_flip($values);
    $nested = [[2, 1], [4, 3], [0, 5]];

    usort($values, $compare);
    uksort($keys, $compare);
    usort($nested, function (array $left, array $right) use ($compare) {
        usort($left, $compare);
        usort($right, $compare);

        return $compare($left, $right);
    });

    return implode(' ', $values) . ' | ' . implode(' ', array_keys($keys)) . ' | ' . json_encode($nested) . ' | '
        . implode(' ', array_udiff([1, 2, 3, 4], [2, 4], $compare)) . ' | '
        . implode(' ', array_uintersect([1, 2, 3, 4], [2, 4], $compare));
}

$alone = [1 => sorted(1), -1 => sorted(-1)];
$coroutines = [spawn(sorted(...), 1), spawn(sorted(...), -1), spawn(sorted(...), 1)];
var_dump(array_map(await(...), $coroutines) === [$alone[1], $alone[-1], $alone[1]]);
echo $alone[1], "\n";

$fails = spawn(function () {
    $values = [2, 1];
    usort($values, function () {
        suspend();
        throw new Exception('refused');
    });
});
$sorts = spawn(sorted(...), 1);

try {
    await($fails);
} catch (Exception $e) {
    echo $e->getMessage(), "\n";
}

var_dump(await($sorts) === $alone[1]);
?>
--EXPECT--
bool(true)
1 2 3 4 5 | 1 2 3 4 5 | [[0,5],[2,1],[4,3]] | 1 3 | 2 4
refused
bool(true)
