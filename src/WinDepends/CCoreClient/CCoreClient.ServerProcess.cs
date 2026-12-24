/*******************************************************************************
*
*  (C) COPYRIGHT AUTHORS, 2025 - 2027
*
*  TITLE:       CCORECLIENT.SERVERPROCESS.CS
*
*  VERSION:     1.01
*
*  DATE:        23 Dec 2026
*  
*  Server process lifecycle routines for Core Server communication class.
*
* THIS CODE AND INFORMATION IS PROVIDED "AS IS" WITHOUT WARRANTY OF
* ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING BUT NOT LIMITED
* TO THE IMPLIED WARRANTIES OF MERCHANTABILITY AND/OR FITNESS FOR A
* PARTICULAR PURPOSE.
*
*******************************************************************************/

using System.Diagnostics;
using System.Net.Sockets;
using System.Text;

namespace WinDepends;

public partial class CCoreClient
{

    /// <summary>
    /// Generates a cryptographically secure random port number within the specified range.
    /// </summary>
    /// <param name="minPort">The minimum port number (inclusive).</param>
    /// <param name="maxPort">The maximum port number (inclusive).</param>
    /// <returns>A random port number between minPort and maxPort.</returns>
    private static int GenerateSecureRandomPort(int minPort, int maxPort)
    {
        using (var rng = System.Security.Cryptography.RandomNumberGenerator.Create())
        {
            byte[] randomBytes = new byte[4];
            rng.GetBytes(randomBytes);
            uint randomValue = BitConverter.ToUInt32(randomBytes, 0);
            return minPort + (int)(randomValue % (uint)(maxPort - minPort + 1));
        }
    }

    /// <summary>
    /// Validates and canonicalizes a server executable path.
    /// </summary>
    /// <param name="filePath">The path to validate.</param>
    /// <param name="canonicalPath">Outputs the canonical (full) path if validation succeeds.</param>
    /// <param name="errorMessage">Outputs an error message if validation fails.</param>
    /// <returns>true if the path is valid; otherwise, false.</returns>
    private static bool ValidateServerPath(string filePath, out string canonicalPath, out string errorMessage)
    {
        canonicalPath = null;
        errorMessage = null;

        if (string.IsNullOrWhiteSpace(filePath))
        {
            errorMessage = "Server application path is not specified";
            return false;
        }

        try
        {
            canonicalPath = Path.GetFullPath(filePath);

            if (!File.Exists(canonicalPath))
            {
                errorMessage = "Server application file does not exist";
                return false;
            }

            string extension = Path.GetExtension(canonicalPath);
            if (!extension.Equals(CConsts.ExeFileExt, StringComparison.OrdinalIgnoreCase))
            {
                errorMessage = "Server application must be an executable file";
                return false;
            }

            return true;
        }
        catch (Exception ex) when (ex is ArgumentException || ex is NotSupportedException ||
                                   ex is PathTooLongException || ex is UnauthorizedAccessException)
        {
            errorMessage = $"Invalid server path: {ex.Message}";
            return false;
        }
    }

    /// <summary>
    /// Cleans up resources after a failed connection attempt.
    /// </summary>
    /// <remarks>
    /// This method forcibly terminates the server process if it's still running,
    /// closes network streams and connections, and sets the error status.
    /// </remarks>
    private void CleanupFailedConnection()
    {
        // Safely terminate process if it's still running and dispose the process
        // object unconditionally, even when it has already exited.
        try
        {
            if (_serverProcess != null && !_serverProcess.HasExited)
            {
                _serverProcess.Kill();
            }
        }
        catch
        {
            ErrorStatus = ServerErrorStatus.GeneralException;
        }
        finally
        {
            _serverProcess?.Dispose();
            _serverProcess = null;
        }

        _dataStream?.Close();
        _dataStream = null;

        _clientConnection?.Close();
        _clientConnection = null;
    }

    /// <summary>
    /// Handles the <see cref="Process.Exited"/> event of the server process.
    /// </summary>
    /// <param name="sender">The source of the event, expected to be an instance of <see cref="Process"/>.</param>
    /// <param name="e">An object that contains no event data.</param>
    /// <remarks>
    /// This method safely extracts the exit code of the terminated process, logs the failure 
    /// using native Windows NTSTATUS translation if applicable, flags the server as requiring a restart, 
    /// and triggers cleanup routines for any active connections.
    /// </remarks>
    private void ServerProcess_Exited(object? sender, EventArgs e)
    {
        if (sender is not Process process)
            return;

        // Ignore exit notifications from a process that is no longer the active
        // server instance, otherwise a stale event from an already replaced
        // server would tear down a healthy newer session.
        if (!ReferenceEquals(process, Volatile.Read(ref _serverProcess)))
            return;

        int exitCode = -1;

        try
        {
            exitCode = process.ExitCode;
        }
        catch
        {
            // Process object may already be disposed.
        }
        _addLogMessage(
            $"Server process terminated unexpectedly: 0x{exitCode.ToString("X8")} ({NativeExceptionHelper.TranslateExceptionCode(exitCode)}).",
            LogMessageType.ErrorOrWarning);

        ErrorStatus = ServerErrorStatus.ServerNeedRestart;
        CleanupFailedConnection();
        OnServerStateChanged();
    }

    /// <summary>
    /// Starts the server process and establishes a network connection.
    /// </summary>
    /// <returns>true if the server started and connection was established successfully; otherwise, false.</returns>
    /// <remarks>
    /// <para>
    /// This method performs the following operations:
    /// </para>
    /// <list type="number">
    /// <item>Validates the server executable path</item>
    /// <item>Attempts to start the server process with a cryptographically secure random port</item>
    /// <item>Establishes a TCP connection to the server</item>
    /// <item>Waits for and validates the server's HELLO message</item>
    /// </list>
    /// <para>
    /// The method will retry up to <see cref="SERVER_START_ATTEMPTS"/> times if port conflicts occur.
    /// In DEBUG builds, the server console window is visible for debugging purposes.
    /// In RELEASE builds, the server runs hidden with no console window.
    /// </para>
    /// </remarks>
    public bool ConnectClient()
    {
        Process tempProcess = null;
        TcpClient tempConnection = null;
        NetworkStream tempStream = null;
        string errMessage, fileName, canonicalPath, validationError, arguments;

        // Tear down any previous session first: this makes ConnectClient
        // idempotent, kills an orphaned previous server process and detaches its
        // Exited handler, so a late exit notification cannot disturb the
        // session established here.
        DisconnectClient();

        try
        {
            fileName = ServerApplication;

            if (!ValidateServerPath(fileName, out canonicalPath, out validationError))
            {
                throw new InvalidOperationException(validationError);
            }

            int startAttempts = SERVER_START_ATTEMPTS;
            int portNumber;

            do
            {
                portNumber = GenerateSecureRandomPort(CConsts.MinPortNumber, CConsts.MaxPortNumber);
                arguments = $"port {portNumber}";

                ProcessStartInfo processInfo = new()
                {
                    FileName = canonicalPath,
                    Arguments = arguments,
                    UseShellExecute = false,
#if DEBUG
                    CreateNoWindow = false,
#else
                    CreateNoWindow = true,
#endif
                    WorkingDirectory = Path.GetDirectoryName(canonicalPath)
                };

                tempProcess = Process.Start(processInfo);
                if (tempProcess == null)
                {
                    throw new Exception("Core process start failure");
                }

                if (!_consoleRun)
                {
                    tempProcess.EnableRaisingEvents = true;
                    tempProcess.Exited += ServerProcess_Exited;
                }

                Thread.Sleep(SERVER_START_DELAY_MS);

                if (tempProcess.HasExited)
                {
                    int exitCode = tempProcess.ExitCode;
                    tempProcess.Dispose();
                    tempProcess = null;

                    if (exitCode != CConsts.SERVER_ERROR_BIND)
                    {
                        throw new Exception($"Server process exited with code {exitCode}");
                    }

                    continue;
                }
                else
                {
                    tempConnection = new();

                    Task connectTask = tempConnection.ConnectAsync(IPAddress, portNumber);

                    // Observe a late fault of the connect task (e.g. when a timed
                    // out attempt is disposed below) so it does not surface as an
                    // unobserved task exception later.
                    _ = connectTask.ContinueWith(t => _ = t.Exception, TaskContinuationOptions.OnlyOnFaulted);

                    if (Task.WaitAny(new[] { connectTask }, CORE_CONNECTION_TIMEOUT) == 0)
                    {
                        if (tempConnection.Connected)
                        {
                            tempStream = tempConnection.GetStream();
                            tempStream.ReadTimeout = CORE_NETWORK_TIMEOUT;
                            tempStream.WriteTimeout = CORE_NETWORK_TIMEOUT;
                            Port = portNumber;
                            break;
                        }
                    }

                    tempConnection.Dispose();
                    tempConnection = null;

                    if (!tempProcess.HasExited)
                    {
                        tempProcess.Kill();
                    }
                    tempProcess.Dispose();
                    tempProcess = null;
                }

            } while (--startAttempts > 0);

            // We couldn't connect server after all attempts.
            if (tempConnection == null || !tempConnection.Connected)
            {
                throw new Exception("Failed to connect to server after multiple attempts");
            }

            _serverProcess = tempProcess;
            _clientConnection = tempConnection;
            _dataStream = tempStream;

            CBufferChain idata = ReceiveReply();

            // ReceiveReply can return a partial (truncated) reply when the
            // connection breaks mid-HELLO while setting ErrorStatus, so require
            // both a non-empty payload and a clean receive status.
            if (idata != null && ErrorStatus == ServerErrorStatus.NoErrors)
            {
                ErrorStatus = ServerErrorStatus.NoErrors;
                _addLogMessage($"Server has been started: {idata.BufferToStringNoCRLF()}", LogMessageType.System);
                return true;
            }
            else
            {
                _addLogMessage($"Server initialization failed, missing server HELLO", LogMessageType.ErrorOrWarning);
                ErrorStatus = ServerErrorStatus.ServerNeedRestart;
                CleanupFailedConnection();
                return false;
            }
        }
        catch (Exception ex)
        {
            if (ex is FileNotFoundException)
            {
                errMessage = $"{ex.Message} was not found, make sure it exist or change path to it: " +
                    $"Main menu -> Options -> Configuration, select Server tab, specify server application location and then press Connect button.";
            }
            else
            {
                errMessage = ex.Message;
            }

            tempStream?.Close();
            tempConnection?.Close();

            // Kill the freshly started server process (if any) before disposing
            // it, otherwise it keeps running as an orphan.
            if (tempProcess != null)
            {
                try
                {
                    if (!tempProcess.HasExited)
                    {
                        tempProcess.Kill(entireProcessTree: true);
                    }
                }
                catch
                {
                    // Process may already be gone.
                }
                tempProcess.Dispose();
            }

            ErrorStatus = ServerErrorStatus.GeneralException;
            CleanupFailedConnection();
            _addLogMessage($"Server failed to start: {errMessage}", LogMessageType.ErrorOrWarning);
            return false;
        }
    }

    /// <summary>
    /// Disconnects from the server and performs cleanup of all network resources.
    /// </summary>
    /// <remarks>
    /// <para>
    /// This method attempts a graceful shutdown by:
    /// </para>
    /// <list type="number">
    /// <item>Sending a shutdown request to the server</item>
    /// <item>Waiting briefly for the server to exit gracefully</item>
    /// <item>Forcibly terminating the server process if necessary</item>
    /// <item>Closing and disposing all network resources</item>
    /// </list>
    /// <para>
    /// This method is safe to call multiple times and handles exceptions internally.
    /// </para>
    /// </remarks>
    public void DisconnectClient()
    {
        // Clear the fields first so concurrent requests fail fast on a session
        // that is being torn down.
        Process process = Interlocked.Exchange(ref _serverProcess, null);
        var dataStream = Interlocked.Exchange(ref _dataStream, null);
        var clientConnection = Interlocked.Exchange(ref _clientConnection, null);

        try
        {
            if (process != null)
            {
                // Detach the Exited handler before the shutdown request is
                // sent: the intentional exit of the server must not be
                // reported as an unexpected termination and must not trigger
                // the failure cleanup path.
                if (!_consoleRun)
                    process.Exited -= ServerProcess_Exited;

                if (!process.HasExited)
                {
                    // Send the graceful shutdown request over the captured
                    // connection. The transport accessors no longer resolve
                    // after the fields above have been cleared, so replicate
                    // the transport send here for the captured stream. Send
                    // failures are swallowed: the kill below guarantees the
                    // server terminates either way.
                    if (dataStream != null && clientConnection is { Connected: true })
                    {
                        try
                        {
                            using BinaryWriter bw = new(dataStream, Encoding.Unicode, true);
                            bw.Write(Encoding.Unicode.GetBytes(CConsts.CMD_SHUTDOWN));
                        }
                        catch
                        {
                            // The connection is going away; nothing to report.
                        }
                    }

                    // Returns as soon as the process exits.
                    if (!process.WaitForExit(SHUTDOWN_WAIT_MS))
                    {
                        process.Kill(entireProcessTree: true);
                        process.WaitForExit(SERVER_SHUTDOWN_FINAL_WAIT_MS);
                    }
                }
            }
        }
        catch (Exception ex)
        {
            _addLogMessage($"Error during server shutdown: {ex.Message}", LogMessageType.ErrorOrWarning);
        }
        finally
        {
            try { dataStream?.Close(); } catch { /* shutdown: nothing to report */ }
            try { clientConnection?.Close(); } catch { /* shutdown: nothing to report */ }
            try { process?.Dispose(); } catch { /* shutdown: nothing to report */ }
        }
    }

    /// <summary>
    /// Execute event callback when server state is changed.
    /// </summary>
    private void OnServerStateChanged()
    {
        ServerStateChanged?.Invoke(this, EventArgs.Empty);
    }
}
