--TEST--
require_once and include_once of one file in several coroutines: the file runs once, and has ended for all of them
--FILE--
<?php

use function Async\{await, spawn, suspend};

require __DIR__ . '/../autoload/wait_until_blocked.inc';

$dir = __DIR__ . '/012-require_once';
mkdir($dir);

function file_of(string $name, string $code): string
{
    global $dir;
    file_put_contents("$dir/$name.php", "<?php\n$code");

    return "$dir/$name.php";
}

/* The outcomes of $count coroutines that need the file. */
function together(Closure $function, int $count = 3): void
{
    $coroutines = [];

    for ($i = 0; $i < $count; $i++) {
        $coroutines[] = spawn($function);
    }

    echo implode(', ', array_map(outcome(...), $coroutines)), "\n";
}

echo "require_once, include_once\n";
$file = file_of('helpers', 'echo "runs\n"; Async\suspend(); if (true) { function helper() { return "helped"; } } Async\suspend(); return "value";');
together(fn () => [require_once $file, helper()] === [true, 'helped'] ? 'again' : helper());
together(fn () => (include_once $file) . helper(), 1);
var_dump(count(array_keys(get_included_files(), realpath($file))));

echo "a file without variables, called for its return value\n";
$file = file_of('plain', 'return Async\suspend() ?? 5;');
together(fn () => require_once $file);

echo "nested files\n";
file_of('inner', 'Async\suspend(); class Inner {} if (true) { class InnerLate {} }');
$outer = file_of('outer', 'Async\suspend(); require_once __DIR__ . "/inner.php"; if (true) { class OuterLate extends InnerLate {} }');
$first = spawn(function () use ($outer) {
    require_once $outer;

    return get_class(new OuterLate());
});
$second = spawn(function () use ($dir) {
    suspend();
    require_once "$dir/inner.php";

    return get_class(new InnerLate());
});
echo outcome($first), ' ', outcome($second), "\n";

echo "an exception, a parse error, no such file, a cancellation\n";
$file = file_of('throws', 'Async\suspend(); throw new Exception("refused");');
together(fn () => require_once $file);
$file = file_of('broken', 'function (');
together(fn () => require_once $file, 2);
together(fn () => @include_once "$dir/later.php", 2);
file_of('later', 'Async\suspend(); return "found";');
together(fn () => include_once "$dir/later.php", 2);
$never = new Async\Future(new Async\FutureState());
$never->ignore();
$file = file_of('waits', 'global $never; Async\await($never);');
$first = spawn(fn () => require_once $file);
$second = spawn(fn () => require_once $file);
$third = spawn(fn () => require_once $file);
wait_until_blocked($first, $second, $third);
$second->cancel(new Async\AsyncCancellation('second'));
echo outcome($second), "\n";
$first->cancel(new Async\AsyncCancellation('first'));
echo outcome($first), ', ', outcome($third), "\n";
?>
--CLEAN--
<?php
array_map(unlink(...), glob(__DIR__ . '/012-require_once/*'));
rmdir(__DIR__ . '/012-require_once');
?>
--EXPECT--
require_once, include_once
runs
'helped', 'again', 'again'
'1helped'
int(1)
a file without variables, called for its return value
5, true, true
nested files
'OuterLate' 'InnerLate'
an exception, a parse error, no such file, a cancellation
Exception: refused, true, true
ParseError: Unclosed '(', true
false, false
'found', true
Async\AsyncCancellation: second
Async\AsyncCancellation: first, true
