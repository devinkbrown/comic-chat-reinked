// SPDX-License-Identifier: AGPL-3.0-or-later
import assert from 'node:assert/strict';
import { once } from 'node:events';
import { execFileSync } from 'node:child_process';

async function connect(port, account, nick, sockets, supervised=false) {
    const ws = new WebSocket('wss://localhost:' + port, ['onyx.irc-media.v1', 'text.ircv3.net']);
    sockets.push(ws);
    ws.binaryType = 'arraybuffer';
    const binary = [];
    let binaryWake;
    const lines = [];
    let wake;
    let observer;
    let closed;
    ws.addEventListener('message', ({data}) => {
        if (data instanceof ArrayBuffer) { binary.push(Buffer.from(data)); binaryWake?.(); return; }
        assert.equal(typeof data, 'string');
        const arrived=data.split(/\r?\n/).filter(Boolean);
        for(const line of arrived) observer?.(line);
        lines.push(...arrived);
        wake?.();
    });
    ws.addEventListener('close', () => { closed?.(); wake?.(); });
    await once(ws, 'open', {signal: AbortSignal.timeout(8000)});
    assert.equal(ws.protocol, 'onyx.irc-media.v1');
    const until = async (marker) => {
        const expires = Date.now() + 8000;
        const commands = [];
        while (Date.now() < expires && ws.readyState === WebSocket.OPEN) {
            while (lines.length) {
                const line = lines.shift();
                const command = line.match(/^(?::\S+ )?([A-Za-z0-9]+)\b/);
                if (command) commands.push(command[1]);
                if (line.includes(marker)) return line;
                if (/\bFAIL\b/.test(line)) throw Error('Unexpected daemon failure awaiting ' + marker + ': ' + line.split(' :')[0]);
            }
            await new Promise(resolve => {
                const timer = setTimeout(resolve, Math.max(1, expires - Date.now()));
                wake = () => { clearTimeout(timer); resolve(); };
            });
            wake = undefined;
        }
        throw Error('Daemon did not send ' + marker + '. Received: ' + commands.slice(-8).join(' / '));
    };
    ws.send('CAP LS 302');
    await until(' LS ');
    ws.send(supervised?'CAP REQ :sasl account-notify':'CAP REQ :sasl');
    await until(' ACK ');
    ws.send('NICK ' + nick);
    ws.send('USER fixture 0 * :Media fixture');
    ws.send('AUTHENTICATE PLAIN');
    await until('AUTHENTICATE +');
    ws.send('AUTHENTICATE ' + Buffer.from('\0' + account + '\0disposable-' + account + '-password').toString('base64'));
    assert.ok((await until(' 900 ')).includes(' ' + account + ' :'));
    await until(' 903 ');
    ws.send('CAP END');
    await until(' 001 ');
    ws.send('IRCX');
    await until(' 800 ');
    ws.send('EVENT ADD MEDIA *');
    async function receiveBinary() {
        if (!binary.length) await new Promise((resolve,reject) => {
            const timer = setTimeout(() => { binaryWake = undefined; reject(Error('Timed out awaiting binary media')); }, 5000);
            binaryWake = () => { clearTimeout(timer); binaryWake = undefined; resolve(); };
        });
        return binary.shift();
    }
    return {send: line => ws.send(line), until, receiveBinary, nick, observe: (line, close) => {observer=line;closed=close;}};
}

export async function verifyDaemonRelay(port, vector, bobIdentity, checkout, nativePeer, wsPeer, ownerPeer, ownerDirectory) {
    assert.ok(Number.isInteger(port) && port > 0 && port <= 65535);
    const sockets = [];
    const {room, wire} = vector;
    try {
        const alice = await connect(port, 'alice', 'MediaAlice', sockets, !!ownerPeer);
        const bob = await connect(port, 'bob', 'MediaBob', sockets, !!ownerPeer);
        for (const peer of [alice, bob]) {
            peer.send('JOIN ' + room);
            await peer.until(' 366 ');
            peer.send('MEDIA JOIN ' + room + ' voice');
            const receipt = await peer.until('MEDIA MACKEY ');
            assert.equal(receipt.split(' ').slice(0, -1).join(' '), ':localhost EVENT ' + peer.nick + ' MEDIA MACKEY ' + room);
            const issued = receipt.split(' ').at(-1);
            assert.ok(/^[A-Za-z0-9+/]{43}=$/.test(issued));
            peer.mac = Buffer.from(issued,'base64');
            peer.keyEvent = receipt;
        }
        if (ownerPeer) {
            for(const peer of [alice,bob]){
                peer.send('MEDIA JOIN '+room+' video');
                peer.send('PING :fixture-video-fence');
                await peer.until('fixture-video-fence');
            }
            const {runLiveOwners}=await import('./media_live_owner.mjs');
            await runLiveOwners(ownerPeer,ownerDirectory,room,alice,bob,vector,bobIdentity);
            return;
        }
        const sendHandshake = value => alice.send('MEDIA E2EE-HANDSHAKE ' + room + ' :' + value);
        sendHandshake(wire);
        await alice.until('UNENROLLED_E2EE_IDENTITY');
        alice.send('IDENTITY ADD primary ' + vector.signer + ' ' + vector.enroll);
        assert.equal(await alice.until(' :IDENTITY ADDED '), ':localhost NOTICE MediaAlice :IDENTITY ADDED label=primary');
        const tampered = Buffer.from(wire, 'base64');
        tampered[tampered.length - 1] ^= 1;
        sendHandshake(tampered.toString('base64'));
        await alice.until('BAD_E2EE_HANDSHAKE');
        sendHandshake(wire);
        const line = await bob.until('MEDIA E2EE-HANDSHAKE ');
        assert.equal(line, ':localhost EVENT MediaBob MEDIA E2EE-HANDSHAKE ' + room + ' MediaAlice :' + wire);
        console.log('Two authenticated WSS subscribers: MACKEY delivery, unenrolled/signed corruption refusals and exact first-party handshake relay passed.');
        if (nativePeer || wsPeer) {
            bob.send('IDENTITY ADD primary ' + bobIdentity.signer + ' ' + bobIdentity.enroll);
            assert.equal(await bob.until(' :IDENTITY ADDED '), ':localhost NOTICE MediaBob :IDENTITY ADDED label=primary');
            bob.send('MEDIA E2EE-HANDSHAKE ' + room + ' :' + bobIdentity.wire);
            const bobPrefix = ':localhost EVENT MediaAlice MEDIA E2EE-HANDSHAKE ' + room + ' MediaBob :';
            const bobEvent = await alice.until('MEDIA E2EE-HANDSHAKE ' + room + ' MediaBob :');
            assert.equal(bobEvent, bobPrefix + bobIdentity.wire);
            if (wsPeer) {
                const {verifyBinaryRelay} = await import('./media_ws_oracle.mjs');
                await verifyBinaryRelay(checkout,wsPeer,alice,bob);
            }
            if (!nativePeer) return;
            const aliceWire = line.slice(line.lastIndexOf(' :') + 2);
            const {firstParty} = await import('./media_pairwise_oracle.mjs');
            const {a,b,group,aad,MooringGroup,challenge} = await firstParty(checkout);
            const sender = Buffer.from(a.attachment).toString('base64url');
            const target = Buffer.from(b.attachment).toString('base64url');
            const transfer = async (epoch, wrapped) => {
                const route = room + ' ' + sender + ' MediaBob ' + target + ' ' + epoch + ' :';
                alice.send('MEDIA E2EE-GROUPKEY ' + route + wrapped);
                const received = await bob.until('MEDIA E2EE-GROUPKEY ');
                const prefix = ':localhost EVENT MediaBob MEDIA E2EE-GROUPKEY ' + room + ' MediaAlice ' +
                    sender + ' MediaBob ' + target + ' ' + epoch + ' :';
                assert.equal(received, prefix + wrapped);
                return received.slice(prefix.length);
            };
            // Both application stacks take turns implementing the leader on
            // this test connection. The same elected leader authors both epochs.
            const nativeWrap = execFileSync(nativePeer,['wrap',bobEvent.slice(bobPrefix.length)], {encoding:'utf8',timeout:10000});
            const delivered = await transfer(8,nativeWrap);
            const opened = await MooringGroup.importKey(Buffer.from(delivered,'base64'),b.session,aad(a,b,8));
            assert.deepEqual(await group.decrypt(await opened.encrypt(challenge)), challenge);
            const browserWrap = await group.exportKeyFor(a.session,aad(a,b,9));
            const received = await transfer(9, Buffer.from(browserWrap).toString('base64'));
            assert.equal(execFileSync(nativePeer,['unwrap',aliceWire,received],{encoding:'utf8',timeout:10000}), 'OK');
            console.log('Pinned daemon relayed fresh native and first-party group-key wraps; each recipient recovered the test group key.');
        }
    } finally {
        for (const ws of sockets) ws.close();
    }
}
