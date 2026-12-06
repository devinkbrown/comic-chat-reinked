# Servers and sign-in

This topic covers the **Servers** page of **View > Options**: encrypted connections, server certificates, Onyx room policy, and the different ways to sign in to an account.

## The Servers page

Choose **View > Options** (Ctrl+Q) and click the **Servers** tab.

- **Network** picks a group of servers. **Add Network** and **Remove Network** create and delete groups. Removing a network that still has servers asks first, because its servers are removed too.
- **Servers** lists the servers in that network. Type an address and click **Add**, or select one and click **Remove**.
- **Connection settings** apply to the selected server.

The settings for each server are described below.

## Encrypted connections (TLS)

**Require TLS** encrypts the connection and checks the server's certificate. Secure IRC normally uses port 6697, which you set in **Connect to port**. New servers default to TLS on port 6697. Servers saved by older versions keep their port and plain connection until you change them.

When the secure connection is ready, the status bar says *Connected securely* or *Connected with post-quantum encryption*, followed by the protection used. Comic Chat prefers a post-quantum hybrid key exchange when the server offers one.

If the secure connection fails, Comic Chat disconnects and tells you to check the server address, TLS port, server certificate and client certificate.

> Some settings turn TLS on for you: choosing a SASL sign-in method, a client certificate, a fingerprint, **Onyx room policy** or **Accept invalid certificates** all need an encrypted connection.

## Accept invalid certificates

**Accept invalid certificates** connects to a server whose certificate is self-signed, expired, issued for another name or from an unknown authority. Comic Chat warns you first and asks you to confirm.

The connection is still encrypted, but nobody has checked who is on the other end. While connected this way, the status bar shows a warning and the server's SHA-256 fingerprint, so you can compare it with the one the server's operator publishes.

This option is not available with **Onyx room policy** or with a SASL sign-in method. A connection made this way never counts as verified for account sign-in, Onyx room policies or calls.

## Fingerprint pinning

For a server that uses its own certificate rather than one from a public authority, enter the certificate's SHA-256 fingerprint in **Fingerprint**. It must be 64 hexadecimal digits.

Comic Chat then accepts only that certificate, whatever its issuer, name or dates, and treats the connection as verified, so account sign-in and Onyx features stay available. If the server presents a different certificate, Comic Chat closes the connection and shows the fingerprint it received.

## Client certificate

**Certificate** names a PEM file holding a TLS client certificate and its unencrypted Ed25519, ECDSA P-256 or RSA private key. Click **...** to browse for it.

Comic Chat reads the file at each connection and sends the certificate when the server asks for one. Services that recognize your certificate's fingerprint (often called CertFP) sign you in with it, whichever sign-in method you choose below.

## Onyx room policy

Turn on **Onyx room policy** for an Onyx server. Comic Chat then requires a verified encrypted connection and checks each room's policy, even if the server does not advertise its Onyx features. See [Onyx servers](onyx.html) for what this means for rooms.

## Sign in using

**Sign in using** chooses how Comic Chat proves who you are. Enter your account name in **Username** when the method needs it.

| Choice | What it does |
|---|---|
| No sign-in | Connects without an account. |
| SASL: best available (SCRAM, then PLAIN) | Signs in during connection with the best method the server offers. |
| SASL: SCRAM-SHA-512 | Signs in with SCRAM-SHA-512 only. |
| SASL: SCRAM-SHA-256 | Signs in with SCRAM-SHA-256 only. |
| SASL: PLAIN | Signs in with PLAIN only. |
| SASL: EXTERNAL (client certificate) | Signs in with the certificate set under **Certificate**. |
| SASL: Onyx session token | Signs in to an Onyx account with an issued session token. |
| Services: NickServ IDENTIFY | Identifies to NickServ after connecting. |
| Services: QuakeNet Q AUTH | Signs in to QuakeNet's Q after connecting. |
| Services: GameSurge AuthServ AUTH | Signs in to GameSurge's AuthServ after connecting. |
| Services: Undernet X LOGIN | Signs in to Undernet's X after connecting. |
| Server password (PASS) | Sends a password to the server itself. |

### SASL sign-in

With a SASL method, Comic Chat signs you in before it joins any room. SCRAM sends proof that you know the password rather than the password itself, and Comic Chat checks the server's own proof in return. With the best-available choice, PLAIN is used only when the server offers no SCRAM method.

For SASL, the password or token is never saved: Comic Chat asks for it each time you connect. The profile keeps only the account name and the method. If the server refuses the login, signs you in to a different account, or registration does not finish, Comic Chat closes the connection and says that account sign-in failed. To switch accounts, disconnect and connect again with the other account.

### Services sign-in

The services methods sign you in by sending a message to the network's services once you are connected. Comic Chat waits up to eight seconds for the service to answer before joining rooms, so you enter them already signed in.

For services and **Server password (PASS)**, you can enter the **Password** on this page and turn on **Remember password**. Remembered passwords are protected with Windows Data Protection, so only your Windows account can read them. Passwords may be up to 1024 characters long.

## The password dialog

When a password is needed and none is remembered, Comic Chat asks for it in a dialog that shows the **Server** and **Username**. Its title says what is wanted:

- **IRC Password**: a server password.
- **Services password**: the password for your account with the network's services.
- **IRC account password**: a SASL account password.
- **Onyx session token**: a session token for an Onyx account. The field is labeled **Token**.

Where a password can be remembered, the dialog has a **Remember Password** check box. Click **OK** to continue, or **Cancel** to stop connecting.

## Two-factor codes

For an Onyx account with two-factor authentication, Comic Chat asks for your code after the password, in the **Two-factor sign-in** dialog.

1. Open your authenticator app.
2. Type the code shown into **Code**.
3. Click **OK**.

Comic Chat opens rooms only after the server confirms the sign-in. With two-factor sign-in, your password cannot contain spaces.

## See also

- [Getting started](getting-started.html)
- [Onyx servers](onyx.html)
- [Troubleshooting](troubleshooting.html)
- [Options](options.html)
