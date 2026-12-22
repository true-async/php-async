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

    echo "signals: ", exec("grep -E 'Sig(Blk|Ign)' /proc/self/status | tr -d '\\t\\n'"), "\n";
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
signals: SigBlk:0000000000000000SigIgn:0000000000000000
stdin: /dev/null
directory: /usr
not found: 127
killed: 9
