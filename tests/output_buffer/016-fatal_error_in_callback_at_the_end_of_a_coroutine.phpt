--TEST--
Output Buffer: a fatal error in a callback at the end of a coroutine, or in the coroutine before it
--SKIPIF--
<?php
if (!function_exists('proc_open')) die('skip proc_open() not available');
?>
--FILE--
<?php
/* The callbacks of the buffers that a coroutine leaves open run when it ends. */
use function Async\delay;
use function Async\spawn;

$fail = static function (): void {
    eval('class Twice {}');
    eval('class Twice {}');
};
$scripts = [
    'in the callback' => static function () use ($fail): void {
        ob_start(static fn() => $fail());
        echo 'text';
    },
    'ob_start() in the callback' => static function (): void {
        ob_start(static fn() => ob_start());
        echo 'text';
    },
    'in the coroutine, and the callback throws' => static function () use ($fail): void {
        ob_start(static fn() => throw new Exception('callback'));
        echo 'text';
        $fail();
    },
];

if (isset($argv[1])) {
    register_shutdown_function(static function (): void {
        echo "\nshutdown function\n";
    });
    spawn($scripts[$argv[1]]);
    delay(3600000);
}

foreach (array_keys($scripts) as $name) {
    echo "-- $name\n";
    $process = proc_open([PHP_BINARY, '-n', '-d', 'display_errors=0', '-d', 'log_errors=1', '-d', 'html_errors=0', __FILE__, $name],
        [1 => ['pipe', 'w'], 2 => ['redirect', 1]], $pipes);
    $output = stream_get_contents($pipes[1]);
    echo preg_replace(['/^(PHP )?Stack trace:\n|^(PHP )?#?\s*\d+\. .*\n|^#\d.*\n/m', '/ \(previously.*| in \S+ on line \d+$/m', '/^\R/m'], '', $output);
    echo 'status ', proc_close($process), "\n";
}
?>
--XLEAK--
Fatal error path leaks due to zend_bailout() longjmp skipping cleanup
--EXPECT--
-- in the callback
PHP Fatal error:  Cannot redeclare class Twice
shutdown function
status 255
-- ob_start() in the callback
PHP Fatal error:  ob_start(): Cannot use output buffering in output buffering display handlers
shutdown function
status 255
-- in the coroutine, and the callback throws
PHP Fatal error:  Cannot redeclare class Twice
text
shutdown function
status 255
