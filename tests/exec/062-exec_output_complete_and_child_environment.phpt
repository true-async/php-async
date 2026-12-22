--TEST--
exec() gets all output of the command, which starts with default signals and no stdin
--SKIPIF--
<?php
if (PHP_OS_FAMILY !== 'Linux') echo "skip Linux only";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;

await(spawn(function () {
    $lost = 0;
    for ($i = 0; $i < 50; $i++) {
        $output = [];
        exec('head -c 60000 /dev/zero | tr "\0" x; echo; echo last', $output);
        $lost += strlen($output[0]) === 60000 && $output[1] === 'last' ? 0 : 1;
    }
    echo "lost: $lost\n";
    echo "large: ", strlen(shell_exec('head -c 3000000 /dev/zero | tr "\0" x')), "\n";

    // The shell exits; what it left behind writes on.
    $start = hrtime(true);
    echo "background: ", exec('echo first; (yes 2>/dev/null &)') !== false ? 'done' : 'failed';
    echo hrtime(true) - $start < 5e9 ? "\n" : " late\n";

    // Signals 1 to 31: the C library keeps 32 and 33 for itself and may ignore them in a child.
    // The shell of busybox ignores SIGQUIT and hands that to a command it runs in its own place, as the last one.
    exec("grep -E 'Sig(Blk|Ign)' /proc/self/status; true", $lines);
    foreach ($lines as $line) {
        [$name, $mask] = preg_split('/:\s*/', $line);
        echo "$name: ", hexdec(substr($mask, -8)) & 0x7fffffff, "\n";
    }
    echo "stdin: ", exec('readlink /proc/self/fd/0'), "\n";
    chdir('/usr');
    echo "directory: ", exec('pwd'), "\n";
    exec('/nonexistent 2>/dev/null', $output, $code);
    echo "not found: $code\n";
    exec('kill -9 $$', $output, $code);
    echo "killed: $code\n";
}));
?>
--EXPECT--
lost: 0
large: 3000000
background: done
SigBlk: 0
SigIgn: 0
stdin: /dev/null
directory: /usr
not found: 127
killed: 9
