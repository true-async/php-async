--TEST--
Future: an exception that nobody has taken ends the script as an uncaught one does, and is reported once
--FILE--
<?php

const HEAD = <<<'PHP'
use Async\Future;
use Async\Scope;
use function Async\suspend;

function settle(): void
{
    for ($i = 0; $i < 10; $i++) {
        suspend();
    }
}

class Holder
{
    public static ?Future $static = null;
    public mixed $held = null;
    public ?Holder $self = null;
}

PHP;

function run(string $name, string $code): void
{
    $file = __DIR__ . '/057-failure_ends_the_script_child.php';
    file_put_contents($file, "<?php\n" . HEAD . $code);
    $process = proc_open(
        [getenv('TEST_PHP_EXECUTABLE'), '-n', '-d', 'display_errors=1', '-d', 'html_errors=0', '-d', 'log_errors=0', $file],
        [1 => ['pipe', 'w'], 2 => ['redirect', 1]],
        $pipes
    );
    $output = stream_get_contents($pipes[1]);
    $status = proc_close($process);
    unlink($file);
    preg_match_all('/^(?:Fatal error: \S+ .*?(?= in )|Next .*?(?= in )|Warning: .*?;|[a-z].*)$|^(?:Fatal error: .*?|Next .*?|Warning: .*?)(?= in |;)/m', $output, $lines);
    echo "$name: ", implode(' | ', $lines[0]), ", status $status\n";
}

$handler = 'set_exception_handler(static function (Throwable $e): void { echo "handler: ", get_class($e), " ", $e->getMessage(), "\n"; });';

run('while the script runs', '$f = Future::failed(new RuntimeException("lost")); suspend(); unset($f); echo "dropped\n"; settle(); echo "not reached\n";');
run('without a scheduler', '$f = Future::failed(new RuntimeException("lost")); unset($f); echo "end\n";');
run('of a callback', '$f = Future::completed(1)->map(static fn() => throw new RuntimeException("lost")); settle(); unset($f); echo "end\n";');
run('two at once', 'Future::failed(new RuntimeException("one")); Future::failed(new RuntimeException("two")); settle(); echo "not reached\n";');
run('kept in a global variable', '$f = Future::failed(new RuntimeException("lost")); echo "end\n";');
run('kept in a static property', 'Holder::$static = Future::failed(new RuntimeException("lost")); echo "end\n";');
run('kept in a cycle', '$h = new Holder(); $h->self = $h; $h->held = Future::failed(new RuntimeException("lost")); unset($h); echo "end\n";');
run('dropped by a shutdown function', 'register_shutdown_function(static function () { Future::failed(new RuntimeException("lost")); echo "shutdown\n"; });');

echo "With a handler\n";
run('while the script runs', $handler . '$f = Future::failed(new RuntimeException("lost")); unset($f); settle(); echo "not reached\n";');
run('after the script', $handler . '$f = Future::failed(new RuntimeException("lost")); suspend(); unset($f); echo "end\n";');
run('kept by two', $handler . '$f = Future::failed(new RuntimeException("one")); Holder::$static = Future::failed(new RuntimeException("two")); echo "end\n";');
run('a handler that fails', 'set_exception_handler(static fn() => throw new LogicException("handler")); $f = Future::failed(new RuntimeException("lost")); echo "end\n";');
run('a handler that always drops one more', 'set_exception_handler(static function ($e): void { echo "handler: ", $e->getMessage(), "\n"; Future::failed(new RuntimeException("more")); }); $f = Future::failed(new RuntimeException("lost")); echo "end\n";');

echo "The first end of the script stays\n";
run('exit()', '$f = Future::failed(new RuntimeException("lost")); exit(3);');
run('exit() with a scheduler', 'suspend(); $f = Future::failed(new RuntimeException("lost")); exit(3);');
run('exit() when it was dropped', 'suspend(); Future::failed(new RuntimeException("lost")); exit(3);');
run('fatal error', '$f = Future::failed(new RuntimeException("lost")); eval("interface A {} class B extends A {}");');
run('uncaught exception', '$f = Future::failed(new RuntimeException("lost")); throw new LogicException("first");');

?>
--CLEAN--
<?php
@unlink(__DIR__ . '/057-failure_ends_the_script_child.php');
?>
--EXPECT--
while the script runs: dropped | Fatal error: Uncaught RuntimeException: lost, status 255
without a scheduler: end | Fatal error: Uncaught RuntimeException: lost, status 255
of a callback: end | Fatal error: Uncaught RuntimeException: lost, status 255
two at once: Fatal error: Uncaught RuntimeException: one | Next RuntimeException: two, status 255
kept in a global variable: end | Fatal error: Uncaught RuntimeException: lost, status 255
kept in a static property: end | Fatal error: Uncaught RuntimeException: lost, status 255
kept in a cycle: end | Fatal error: Uncaught RuntimeException: lost, status 255
dropped by a shutdown function: shutdown | Fatal error: Uncaught RuntimeException: lost, status 255
With a handler
while the script runs: handler: RuntimeException lost, status 0
after the script: end | handler: RuntimeException lost, status 0
kept by two: end | handler: RuntimeException one | handler: RuntimeException two, status 0
a handler that fails: end | Fatal error: Uncaught LogicException: handler, status 255
a handler that always drops one more: end | handler: lost | handler: more | handler: more | Fatal error: Uncaught RuntimeException: more, status 255
The first end of the script stays
exit(): , status 3
exit() with a scheduler: , status 3
exit() when it was dropped: , status 3
fatal error: Fatal error: Class B cannot extend interface A, status 255
uncaught exception: Fatal error: Uncaught LogicException: first, status 255
