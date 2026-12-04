// SPDX-License-Identifier: AGPL-3.0-or-later
// All keys in this fixture are public deterministic test material.
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createECDH } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';

export const room = '#Media[Review]';
const rev = 'd32dae705b199326cfe43a2b9664bd075488d577';
const range = (start, length) => Uint8Array.from({length}, (_, i) => start + i);
const b64url = value => Buffer.from(value).toString('base64url');
const hex = value => Buffer.from(value).toString('hex');
const bytes = (key) => crypto.subtle.exportKey('raw', key);

export async function firstParty(checkout) {
    const read = name => execFileSync('git', ['-C', checkout, 'show', rev + ':src/lib/cadence-media/' + name + '.ts'], {encoding:'utf8'}).replaceAll('\r\n', '\n');
    const load = (name, dependency) => {
        const src = read(name).replace("import { ReplayGuard } from './replayWindow';", '').replace(/^export /gm, '');
        const className = name === 'replayWindow' ? 'ReplayGuard' : name;
        return Function(...(dependency ? ['ReplayGuard'] : []), stripTypeScriptTypes(src) + '\nreturn ' + className)(...(dependency ? [dependency] : []));
    };
    const ReplayGuard = load('replayWindow');
    const MooringSession = load('MooringSession', ReplayGuard);
    const MooringGroup = load('MooringGroup', ReplayGuard);
    const engine = read('MediaEngine');
    const start = engine.indexOf('function bytesHex('), end = engine.indexOf('function mediaHandshakeTranscript(');
    assert.ok(start >= 0 && end > start);
    const {mediaPairwiseInfo, mediaGroupWrapAad} = Function(stripTypeScriptTypes(engine.slice(start,end)) + '\nreturn {mediaPairwiseInfo, mediaGroupWrapAad}')();
    async function member(nick, scalar, nonceStart, attachStart, prefixStart) {
        const d = new Uint8Array(32); d[31] = scalar;
        const e = createECDH('prime256v1'); e.setPrivateKey(d);
        const pub = e.getPublicKey();
        const jwk = {kty:'EC', crv:'P-256', x:b64url(pub.subarray(1,33)), y:b64url(pub.subarray(33))};
        const alg = {name:'ECDH', namedCurve:'P-256'};
        const privateKey = await crypto.subtle.importKey('jwk', {...jwk, d:b64url(d)}, alg, true, ['deriveBits']);
        const publicKey = await crypto.subtle.importKey('raw', pub, alg, true, []);
        const session = MooringSession.fromKeyPair({privateKey, publicKey});
        // Fix only test randomness. Encryption, HKDF and formatting below run upstream.
        session.sendIvPrefix.set(range(prefixStart,8));
        const attachment = range(attachStart,16);
        return {nick, session, pub, nonce:range(nonceStart,32), attachment, tuple:nick.toLowerCase() + ':' + b64url(attachment)};
    }
    const a = await member('MediaAlice',2,32,1,96), b = await member('MediaBob',3,160,128,160);
    const groupRaw = range(80,32);
    const group = new MooringGroup(await crypto.subtle.importKey('raw', groupRaw, 'AES-GCM', true, ['encrypt','decrypt']));
    for (const [self, peer] of [[a,b],[b,a]]) {
        await self.session.ingestPeerKey(peer.pub, mediaPairwiseInfo(room, self.pub, self.nonce, peer.pub, peer.nonce));
    }
    const aad = (sender,target,epoch) => mediaGroupWrapAad(room,sender.tuple,target.tuple,epoch);
    const aWrap = await group.exportKeyFor(a.session,aad(a,b,7));
    const bWrap = await group.exportKeyFor(b.session,aad(b,a,7));
    const opened = await MooringGroup.importKey(aWrap,b.session,aad(a,b,7));
    const challenge = new TextEncoder().encode('pairwise fixture');
    assert.deepEqual(await group.decrypt(await opened.encrypt(challenge)), challenge);
    await assert.rejects(MooringGroup.importKey(aWrap,b.session,aad(a,b,7)));
    const vector = {aliceSend:hex(await bytes(a.session.sendKey)), aliceReceive:hex(await bytes(a.session.receiveKey)),
        bobSend:hex(await bytes(b.session.sendKey)), bobReceive:hex(await bytes(b.session.receiveKey)),
        aliceWrap:hex(aWrap), bobWrap:hex(bWrap)};
    return {vector,a,b,group,aad,MooringGroup,challenge};
}

if (import.meta.main) {
    const {vector} = await firstParty(process.argv[2]);
    if (process.argv[3] === '--print-vector') console.log(JSON.stringify(vector,null,2));
    else {
        assert.deepEqual(vector, JSON.parse(readFileSync(new URL('./media_pairwise_v2.json',import.meta.url))));
        console.log('Exact first-party directional keys, both group wraps, import and replay rejection passed.');
    }
}
