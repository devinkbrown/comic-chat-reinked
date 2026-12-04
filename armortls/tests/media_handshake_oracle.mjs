// SPDX-License-Identifier: AGPL-3.0-or-later
// Node 24+, git. Execute the pinned client's actual sender and transcript
// functions with deterministic test-only keys and a captured wire callback.
import { execFileSync } from 'node:child_process';
import { createECDH, createPrivateKey, createPublicKey, sign } from 'node:crypto';
import { stripTypeScriptTypes } from 'node:module';
import { readFileSync } from 'node:fs';
import assert from 'node:assert/strict';

const revision = 'd32dae705b199326cfe43a2b9664bd075488d577';
const object = revision + ':src/lib/cadence-media/MediaEngine.ts';
const source = execFileSync('git', ['-C', process.argv[2], 'show', object], {encoding: 'utf8'}).replaceAll('\r\n', '\n');
function section(start, end) {
    const i = source.indexOf(start);
    const j = source.indexOf(end, i);
    if (i < 0 || j < 0) throw Error('Missing source at the pinned revision');
    return source.slice(i, j + end.length);
}
const methods = [
    section('const MEDIA_CALL_NONCE_BYTES', 'const MEDIA_HANDSHAKE_VERSION = 2;'),
    section('function mediaHandshakeTranscript(', '\n}'),
    'class CadenceMediaEngine {',
    section('  private static toB64(', '\n  }'),
    section('  private async sendMooringHandshake(', '\n  }'),
    '}',
].join('\n');
const Engine = Function(stripTypeScriptTypes(methods) + '\nreturn CadenceMediaEngine;')();
async function handshakeFor(account, seedByte, staticScalar, ephemeralScalar, nonceStart, attachmentStart) {
    const seed = Buffer.alloc(32, seedByte);
    const key = createPrivateKey({key: Buffer.concat([Buffer.from('302e020100300506032b657004220420', 'hex'), seed]), type: 'pkcs8', format: 'der'});
    const signer = createPublicKey(key).export({format: 'der', type: 'spki'}).subarray(-32);
    function point(scalar) {
        const ecdh = createECDH('prime256v1');
        ecdh.setPrivateKey(Buffer.from([scalar]));
        return ecdh.getPublicKey();
    }
    const test = new Engine();
    const room = '#Media[Review]';
    const context = {};
    Object.assign(test, {
        activeRoom: room,
        mediaAttachmentId: Uint8Array.from({length: 16}, (_, i) => i + attachmentStart),
        mediaCallNonce: Uint8Array.from({length: 32}, (_, i) => i + nonceStart),
        callGuard: {capture: () => 1, isCurrent: () => true},
        identityContext: () => context, sameIdentityContext: (a, b) => a === b,
        identityAdapter: {signHandshake: async (_, bytes) => sign(null, bytes, key)},
        ensureScopedPublicIdentity: async () => ({ecdhPublicRaw: point(staticScalar), signingPublicRaw: signer}),
        ensureMediaEphemeralKeyPair: async () => ({publicKey: await crypto.subtle.importKey('raw', point(ephemeralScalar), {name: 'ECDH', namedCurve: 'P-256'}, true, [])}),
    });
    let vector;
    test.client = {sendRaw(command, kind, channel, wire) {
        if (command !== 'MEDIA' || kind !== 'E2EE-HANDSHAKE' || channel !== room) throw Error('Unexpected sender output');
        const assertion = Buffer.concat([Buffer.from('ONYX-ACCOUNT-IDENTITY-v1\0' + account + '\0primary\0'), signer]);
        vector = {room, signer: signer.toString('hex'), static: point(staticScalar).toString('hex'),
            ephemeral: point(ephemeralScalar).toString('hex'), wire, enroll: sign(null, assertion, key).toString('hex')};
    }};
    await test.sendMooringHandshake(room);
    return vector;
}
const vector = await handshakeFor('alice', 0x42, 1, 2, 32, 1);
assert.equal(vector.wire, readFileSync(new URL('./media_handshake_v2.b64', import.meta.url), 'utf8').trimEnd());
if (!process.argv[3]) {
    console.log('Pinned first-party sender matches native verifier fixture.');
} else {
    const { verifyDaemonRelay } = await import('./media_handshake_relay.mjs');
    const bob = await handshakeFor('bob', 0x43, 4, 3, 160, 128);
    await verifyDaemonRelay(Number(process.argv[3]), vector, bob, process.argv[2], process.argv[4], process.argv[5], process.argv[6], process.argv[7]);
}
