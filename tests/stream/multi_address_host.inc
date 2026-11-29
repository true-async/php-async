<?php

/** The host the multi-address tests resolve: localhost, or ASYNC_TEST_MULTI_ADDRESS_HOST. */
function multi_address_host(): string
{
    return getenv('ASYNC_TEST_MULTI_ADDRESS_HOST') ?: 'localhost';
}

/**
 * The distinct addresses of multi_address_host() in resolution order, IPv6 ones in brackets; null unless
 * there are at least two and this machine can listen on each. With $sameFamily, only the addresses of the
 * first one's family count.
 */
function multi_address_host_addresses(bool $sameFamily = false): ?array
{
    $addresses = [];
    $family = null;

    foreach (socket_addrinfo_lookup(multi_address_host(), null, ['ai_socktype' => SOCK_STREAM]) ?: [] as $info) {
        $explained = socket_addrinfo_explain($info);
        $family ??= $explained['ai_family'];

        if ($sameFamily && $explained['ai_family'] !== $family) {
            continue;
        }

        $addr = $explained['ai_addr'];
        $addresses[] = isset($addr['sin6_addr']) ? '[' . $addr['sin6_addr'] . ']' : $addr['sin_addr'];
    }

    $addresses = array_values(array_unique($addresses));

    if (count($addresses) < 2) {
        return null;
    }

    foreach ($addresses as $address) {
        $server = @stream_socket_server("tcp://$address:0");

        if ($server === false) {
            return null;
        }

        fclose($server);
    }

    return $addresses;
}
