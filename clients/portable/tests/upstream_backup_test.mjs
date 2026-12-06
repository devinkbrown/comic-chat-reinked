import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { readFileSync,writeFileSync,mkdtempSync,rmSync } from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import { registerHooks } from 'node:module';
import { resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { pathToFileURL } from 'node:url';

// Usage: node upstream_backup_test.mjs <onyx_group_test executable> <checkout of first-party Onyx client>
// The fixture uses the reference TypeScript directly. The Windows test environment
// needs the Qt runtime DLL directory on PATH, as for onyx_group_test itself.
if (process.argv.length !== 4) throw Error('Expected a native test executable and first-party checkout');
registerHooks({
    resolve(specifier, context, next) {
        try { return next(specifier, context); }
        catch (error) {
            if (specifier.startsWith('.')) return next(specifier + '.ts', context);
            throw error;
        }
    }
});
function upstream(relative) {
    return import(pathToFileURL(resolve(process.argv[3], relative)).href);
}
const { encryptPortableGroupBackup,encryptGroupBackup,decryptGroupBackup } = await upstream('elm/runtime/crypto-backup.ts');
const { openGroupMessage } = await upstream('src/lib/e2ee/groupEnvelope.ts');
const folder=mkdtempSync(join(tmpdir(),'comic-group-backup-'));
const peer = spawn(resolve(process.argv[2]), ['--peer', 'alice'], { stdio: ['pipe', 'pipe', 'inherit'] });
const output = createInterface({ input: peer.stdout })[Symbol.asyncIterator]();
async function read() {
    const result = await output.next();
    assert.equal(result.done, false);
    return result.value;
}
async function request(command) {
    peer.stdin.write(command + '\n');
    return read();
}
try {
    const [, account, device, record, fingerprint] = (await read()).split(' ');
    assert.equal(await request(['TRUST', account, device, record, fingerprint].join(' ')), 'OK');
    assert.equal(await request('CONFIGURE ' + device), 'OK');
    assert.equal(await request('GENESIS'), 'OK');
    assert.equal(await request('ROTATE'), '2');
    const commit = await read(), welcome = await read();
    assert.equal(await request('RECEIVE alice ' + commit), 'HELD');
    assert.equal(await request('RECEIVE alice ' + welcome), 'READY');
    const backup = new Uint8Array(readFileSync(await request('BACKUP')));
    const passphrase = new TextEncoder().encode('local backup fixture passphrase');
    const recovery = await decryptGroupBackup(backup, passphrase);
    assert.ok(recovery);
    try {
        assert.equal(recovery.metadata.commitHash, await request('HASH'));
        assert.equal(recovery.metadata.epoch, 1);
        assert.equal(recovery.metadata.deviceId, device);
        const key = await crypto.subtle.importKey('raw', recovery.epochKey, 'AES-GCM', false, ['decrypt']);
        const text = 'Verified independently with the recovered epoch key';
        const sealed = await request('SEAL ' + Buffer.from(text).toString('hex'));
        assert.equal(await openGroupMessage(key, '#group', sealed, 1), text);
        const passwordText='disposable-archive-passphrase', password=new TextEncoder().encode(passwordText);
        const body=Buffer.from(commit.split(' :')[1],'base64url');
        const info=recovery.metadata;
        const portable={version:2,kind:'room-epoch-history',networkId:info.networkId,accountId:info.accountId,
            exportingDeviceId:device,room:info.room,epoch:1,commitHashHex:info.commitHash,membershipDigestHex:info.membershipDigest,
            epochKeyB64url:Buffer.from(recovery.epochKey).toString('base64url'),receipt:{
                signedCommitPayload:commit.split(' :')[1],fromAccount:account,fromDevice:device,
                signerPublicKeyB64url:body.subarray(12+151,12+151+32).toString('base64url'),signerFingerprintHex:fingerprint,
                acceptanceTrust:'pinned',acceptedMembershipRevision:'test-membership-1',acceptedMappingScheme:'ascii',provenance:'source-observed-acceptance'
            }};
        const oldHead=await request('HASH');
        assert.equal(await request('ROTATE'),'2');
        const c2=await read(),w2=await read();
        assert.equal(await request('RECEIVE alice '+c2),'HELD');
        assert.equal(await request('RECEIVE alice '+w2),'READY');
        const liveHead=await request('HASH');assert.notEqual(liveHead,oldHead);
        const filename=join(folder,'recovery.ogbk'), name=Buffer.from(filename).toString('base64url');
        const open=()=>request('ARCHIVE_OPEN 1 '+name+' '+passwordText+' '+sealed);
        async function verify(bytes,ok){
            assert.ok(bytes);writeFileSync(filename,bytes);assert.equal(await open(),ok?Buffer.from(text).toString('hex'):'REJECT');
            assert.equal(await request('HASH'),liveHead);
        }
        await verify(await encryptGroupBackup({metadata:info,epochKey:recovery.epochKey,password}),true);
        await verify(await encryptPortableGroupBackup(portable,password),true);
        await verify(await encryptPortableGroupBackup({...portable,room:'#other'},password),false);
        await verify(await encryptPortableGroupBackup({...portable,accountId:'other'},password),false);
        await verify(await encryptPortableGroupBackup({...portable,epochKeyB64url:Buffer.alloc(32,9).toString('base64url')},password),false);
        await verify(await encryptPortableGroupBackup({...portable,receipt:{...portable.receipt,signedCommitPayload:c2.split(' :')[1]}},password),false);
        await verify(await encryptGroupBackup({metadata:info,epochKey:new Uint8Array(32).fill(6),password}),false);
        const altered=await encryptPortableGroupBackup(portable,password);altered[altered.length-1]^=1;await verify(altered,false);
        const good=Buffer.from(await encryptPortableGroupBackup(portable,password));
        for(const [offset, value, width] of [[8,599999,4],[8,2000001,4],[12,65535,2],[30,0,1],[43,0xffffffff,4]]){
            const bad=Buffer.from(good);bad.writeUIntBE(value,offset,width);await verify(bad,false);
        }
        await verify(good.subarray(0,good.length-1),false);
        await verify(Buffer.concat([good,Buffer.from([0])]),false);
        writeFileSync(filename,good);
        assert.equal(await request('ARCHIVE_OPEN 1 '+name+' incorrect-archive-pass '+sealed),'REJECT');
        assert.equal(await request('ARCHIVE_OPEN 2 '+name+' '+passwordText+' '+sealed),'REJECT');
        assert.equal(await request('OPEN '+sealed),'REJECT');
        assert.ok((await request('SEAL 616263')).startsWith('ONYXROOM1 '));
        assert.equal(await decryptGroupBackup(backup, new TextEncoder().encode('incorrect passphrase')), null);
        backup[backup.length - 1] ^= 1;
        assert.equal(await decryptGroupBackup(backup, passphrase), null);
    } finally {
        recovery.epochKey.fill(0);
        passphrase.fill(0);
    }
    console.log('Native and first-party ONYXGBK1/ONYXGBK2 recovery, old-epoch message opening, replay, owner, receipt, KDF bounds, wrong password and tampering checks passed.');
} finally {
    peer.stdin.end();
    rmSync(folder,{recursive:true,force:true});
}
