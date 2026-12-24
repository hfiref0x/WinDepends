/*******************************************************************************
*
*  (C) COPYRIGHT AUTHORS, 2025 - 2027
*
*  TITLE:       MAINFORM.FILEOPERATIONS.CS
*
*  VERSION:     1.01
*
*  DATE:        23 Dec 2026
*  
*  File and session open/save routines for main form.
*
* THIS CODE AND INFORMATION IS PROVIDED "AS IS" WITHOUT WARRANTY OF
* ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING BUT NOT LIMITED
* TO THE IMPLIED WARRANTIES OF MERCHANTABILITY AND/OR FITNESS FOR A
* PARTICULAR PURPOSE.
*
*******************************************************************************/

namespace WinDepends;

public partial class MainForm
{
    private void PostOpenFileUpdateControls(string fileName)
    {
        var suffix = CUtils.IsAdministrator
            ? Environment.Is64BitProcess ? CConsts.Admin64Msg : CConsts.AdminMsg
            : Environment.Is64BitProcess ? CConsts.SixtyFourBitsMsg : "";

        _mruList.AddFile(fileName);
        this.Text = $"{CConsts.ProgramName}{suffix} [{Path.GetFileName(fileName)}]";
    }

    private void MenuCloseItem_Click(object sender, EventArgs e)
    {
        if (_depends != null)
        {
            CloseInputFile();
        }
    }

    /// <summary>
    /// Disposes resources allocated for currently opened file and resets output controls.
    /// </summary>
    private void CloseInputFile()
    {
        if (_depends != null)
        {
            var programTitle = CUtils.IsAdministrator
           ? Environment.Is64BitProcess ? CConsts.Admin64Msg : CConsts.AdminMsg
           : Environment.Is64BitProcess ? CConsts.SixtyFourBitsMsg : "";

            this.Text = $"{CConsts.ProgramName}{programTitle}";

            _depends = null;
            _rootNode = null;
        }

        ResetFileView();
    }

    /// <summary>
    /// Opens input file from file system.
    /// </summary>
    /// <param name="fileName"></param>
    private async Task<FileOpenResult> OpenInputFileInternalAsync(string? fileName)
    {
        bool bResult = false;

        string fileExt = Path.GetExtension(fileName);

        bool bSessionFile = fileExt.Equals(CConsts.WinDependsSessionFileExt, StringComparison.OrdinalIgnoreCase);
        CancellationToken cancellationToken = _openCts?.Token ?? CancellationToken.None;

        if (bSessionFile)
        {
            if (_configuration.ClearLogOnFileOpen)
            {
                RichEditLog_ClearLog();
            }
            bResult = await OpenSessionFileAsync(fileName, cancellationToken);
            if (cancellationToken.IsCancellationRequested)
            {
                return FileOpenResult.Cancelled;
            }
        }
        else
        {
            //
            // Display file open settings dialog depending on global settings.
            //
            CFileOpenSettings fileOpenSettings = new(_configuration);

            if (!fileOpenSettings.UseAsDefault)
            {
                using (FileOpenForm fileOpenForm = new(_configuration.EscKeyEnabled, fileOpenSettings, fileName))
                {
                    fileOpenForm.Font = this.Font;

                    //
                    // Update global settings if use as default is checked.
                    //
                    if (fileOpenForm.ShowDialog() == DialogResult.OK)
                    {
                        if (fileOpenSettings.UseAsDefault)
                        {
                            _configuration.UseStats = fileOpenSettings.UseStats;
                            _configuration.ProcessRelocsForImage = fileOpenSettings.ProcessRelocsForImage;
                            _configuration.UseCustomImageBase = fileOpenSettings.UseCustomImageBase;
                            _configuration.CustomImageBase = fileOpenSettings.CustomImageBase;
                            _configuration.PropagateSettingsOnDependencies = fileOpenSettings.PropagateSettingsOnDependencies;
                            _configuration.ExpandForwarders = fileOpenSettings.ExpandForwarders;
                            _configuration.EnableExperimentalFeatures = fileOpenSettings.EnableExperimentalFeatures;
                            _configuration.AnalysisSettingsUseAsDefault = true;
                        }
                    }
                    else
                    {
                        //
                        // User cancelled file opening, return.
                        //
                        return FileOpenResult.Cancelled;
                    }
                }

                Activate();
            }

            CloseInputFile();

            AppLogger.LogExt($"Opening \"{fileName}\" for analysis.", LogMessageType.Information);

            if (_configuration.ClearLogOnFileOpen)
            {
                RichEditLog_ClearLog();
            }

            CConfiguration analysisConfiguration = new(_configuration);
            Dictionary<int, FunctionHashObject> analysisImportsHashTable = [];

            _parentImportsHashTable.Clear();

            // Create new root object and output it submodules.
            _depends = new(fileName)
            {
                // Remember node max depth value.
                SessionNodeMaxDepth = _configuration.ModuleNodeDepthMax
            };

            if (_depends.RootModule != null)
            {
                CDependsAnalysisContext analysisContext = new(analysisConfiguration,
                    _depends.RootModule,
                    analysisImportsHashTable,
                    AppLogger.LogExt,
                    ReportAnalysisProgress,
                    cancellationToken);

                CDependsModelAnalysisRequest analysisRequest = new(_depends, fileOpenSettings, analysisContext);

                CDependsModelAnalysisResult analysisResult;

                try
                {
                    analysisResult = await Task.Run(() => _analysisService.AnalyzeModel(analysisRequest),
                        cancellationToken);
                }
                catch (OperationCanceledException)
                {
                    CloseInputFile();
                    return FileOpenResult.Cancelled;
                }

                foreach (KeyValuePair<int, FunctionHashObject> entry in analysisImportsHashTable)
                {
                    _parentImportsHashTable.Add(entry.Key, entry.Value);
                }

                CDependsPopulationResult populationResult;

                TVModules.BeginUpdate();
                try
                {
                    populationResult = RenderAnalyzedModel(analysisResult.Depends);
                    _rootNode = populationResult.RootNode;
                    _rootNode?.Expand();

#if DEBUG
                    ValidateDuplicateObservations();
#endif
                }
                finally
                {
                    TVModules.EndUpdate();
                }

                LVModules.BeginUpdate();
                try
                {
                    LVModules.VirtualListSize = _loadedModulesList.Count;
                    LVModulesSort(
                        LVModules,
                        _configuration.SortColumnModules,
                        _lvModulesSortOrder,
                        _loadedModulesList,
                        DisplayCacheType.Modules);
                }
                finally
                {
                    LVModules.EndUpdate();
                }

                bResult = populationResult.IsSuccess;
            }

        }

        if (bResult)
        {
            PostOpenFileUpdateControls(fileName);

            if (_configuration.AutoExpands)
            {
                ExpandAllModulesWithUpdate();
            }
        }

        SaveToolButton.Enabled = bResult;
        CopyToolButton.Enabled = bResult;

        if (TVModules.Nodes.Count > 0)
        {
            TVModules.SelectedNode = TVModules.Nodes[0];
        }

        if (bResult && bSessionFile)
            return FileOpenResult.SuccessSession;

        return bResult ? FileOpenResult.Success : FileOpenResult.Failure;
    }

    /// <summary>
    /// Opens input file from file system.
    /// </summary>
    /// <param name="fileName"></param>
    private async Task<bool> OpenInputFileAsync(string? fileName)
    {
        if (_openInputFileInProgress)
        {
            AppLogger.LogExt(
                "An open operation is already in progress.",
                LogMessageType.ErrorOrWarning);
            return false;
        }

        _openInputFileInProgress = true;
        _openCts = new CancellationTokenSource();

        try
        {
            CFileOpenState state = new(fileName);
            return await CFileOpenOrchestrationService.ExecuteAsync(
                       state,
                       OpenInputFileInternalAsync,
                       UpdateOperationStatus,
                       SetOpenInputUiEnabled,
                       () => TVModules.Focus());
        }
        finally
        {
            _openCts.Dispose();
            _openCts = null;
            _openInputFileInProgress = false;
            if (_closeRequested && !IsDisposed)
            {
                BeginInvoke(new Action(Close));
            }
        }
    }

    /// <summary>
    /// Opens WinDepends serialized session file.
    /// </summary>
    /// <param name="fileName"></param>
    private async Task<bool> OpenSessionFileAsync(string? fileName, CancellationToken cancellationToken)
    {
        CDepends? loadedDepends;
        bool isCompressed = _configuration.CompressSessionFiles;

        CloseInputFile();
        _sessionRenderCounter = 0;

        loadedDepends = await Task.Run(() => LoadSessionObjectFromFile(fileName, isCompressed));

        if (cancellationToken.IsCancellationRequested)
        {
            UpdateOperationStatus(string.Empty);
            return false;
        }

        _depends = loadedDepends;
        if (_depends == null)
        {
            // Deserialization failed, leaving.
            return false;
        }

        AppLogger.LogExt($"Openning session file \"{fileName}\"", LogMessageType.System);

        if (_depends.RootModule != null)
        {
            try
            {
                // Insert tree modules from session file.
                TVModules.BeginUpdate();
                try
                {
                    PopulateSessionObjectToLists(_depends.RootModule);
                    // Expand root module.
                    _rootNode?.Expand();
#if DEBUG
                    ValidateDuplicateObservations();
#endif
                }
                finally { TVModules.EndUpdate(); }

                // Insert list modules from session file.
                LVModules.BeginUpdate();
                try
                {
                    LVModules.VirtualListSize = _loadedModulesList.Count;
                    LVModulesSort(LVModules, _configuration.SortColumnModules,
                        _lvModulesSortOrder, _loadedModulesList, DisplayCacheType.Modules);
                }
                finally { LVModules.EndUpdate(); }

                // Restore important module related warnings/errors in the log.
                foreach (var entry in _depends.ModuleAnalysisLog)
                {
                    AppLogger.LogExt(entry.LoggedMessage, LogMessageType.ContentDefined,
                        entry.EntryColor, true, false);
                }
            }
            catch (OperationCanceledException)
            {
                CloseInputFile();
                return false;
            }
        }
        else
        {
            // Corrupted file, leaving.
            _depends = null;
            _rootNode = null;
            return false;
        }

        return true;
    }

    private CDepends? LoadSessionObjectFromFile(string fileName, bool bIsCompressed = true)
    {
        try
        {
            if (bIsCompressed)
            {
                return (CDepends)CUtils.LoadPackedObjectFromFile(fileName, typeof(CDepends), UpdateOperationStatus);
            }
            else
            {
                return (CDepends)CUtils.LoadObjectFromFilePlainText(fileName, typeof(CDepends));
            }
        }
        catch (Exception ex)
        {
            string exceptionMessage;

            if (ex.InnerException != null)
            {
                exceptionMessage = ex.InnerException.Message;
            }
            else
            {
                exceptionMessage = ex.Message;
            }

            AppLogger.LogExt($"Session file \"{fileName}\" could not be opened because \"" +
                $"{exceptionMessage}\"",
                LogMessageType.ErrorOrWarning);
        }

        UpdateOperationStatus(string.Empty);
        return null;
    }

    /// <summary>
    /// Save/SaveAs handler.
    /// </summary>
    /// <param name="saveAs">Works as Save or SaveAs depending on this flag.</param>
    /// <param name="useCompression">If true then enabled compression for saved file.</param>
    /// <remarks>
    /// <para>
    /// The session state identity is updated only after the save dialog has
    /// been confirmed and the data has been written, so cancelling Save As
    /// does not destroy the saved-state identity of a loaded session.
    /// </para>
    /// <para>
    /// Serialization and compression run on a worker thread so the UI stays
    /// responsive; the user interface is disabled for the duration of the
    /// save to prevent re-entrancy.
    /// </para>
    /// </remarks>
    private async void SaveSessionObjectToFile(bool saveAs, bool useCompression = true)
    {
        string fileName;
        bool jsonOutput = false;

        if (_depends == null)
        {
            return;
        }

        bool isSavedSessionView = _depends.IsSavedSessionView;
        string currentSessionFileName = _depends.SessionFileName;

        // We want a new filename when saving as, or when the session has none yet.
        bool needsNewFileName = saveAs ||
            (!isSavedSessionView && string.IsNullOrEmpty(currentSessionFileName));

        if (needsNewFileName)
        {
            if (SaveFileDialog1.ShowDialog() != DialogResult.OK)
            {
                return;
            }

            fileName = SaveFileDialog1.FileName;

            if (SaveFileDialog1.FilterIndex == 2) //JSON output file.
            {
                useCompression = false;
                jsonOutput = true;
            }
            else // WDS optionally packed file.
            {
                // Save system information into file also.
                if (_depends.SystemInformation.Count == 0)
                {
                    CUtils.CollectSystemInformation(_depends.SystemInformation);
                }

                isSavedSessionView = true;
                currentSessionFileName = fileName;
            }
        }
        else
        {
            // This is loaded session, just save as is.
            fileName = currentSessionFileName;
        }

        SetOpenInputUiEnabled(false);

        bool bSaved = false;

        try
        {
            string targetFileName = fileName;
            bool compress = useCompression;

            bSaved = await Task.Run(() => compress
                ? CUtils.SavePackedObjectToFile(targetFileName, _depends, typeof(CDepends), UpdateOperationStatus)
                : CUtils.SaveObjectToFilePlainText(targetFileName, _depends, typeof(CDepends)));

            if (IsDisposed || _shutdownInProgress)
            {
                return;
            }

            if (bSaved && !jsonOutput)
            {
                // Update the saved-state identity only after a successful save.
                _depends.IsSavedSessionView = isSavedSessionView;
                _depends.SessionFileName = fileName;
            }
        }
        catch (Exception ex)
        {
            if (!IsDisposed && !_shutdownInProgress)
            {
                string exceptionMessage;

                if (ex.InnerException != null)
                {
                    exceptionMessage = ex.InnerException.Message;
                }
                else
                {
                    exceptionMessage = ex.Message;
                }

                AppLogger.LogExt($"Error: Session file \"{fileName}\" could not be saved because \"" +
                    $"{exceptionMessage}\"", LogMessageType.ErrorOrWarning);
            }
        }
        finally
        {
            if (!IsDisposed && !_shutdownInProgress)
            {
                SetOpenInputUiEnabled(true);
            }

            UpdateOperationStatus(string.Empty);
        }

        if (bSaved && !IsDisposed && !_shutdownInProgress)
        {
            AppLogger.Log($"File \"{fileName}\" has been saved.", LogMessageType.System);
        }
    }

    private void MainMenuSave_Click(object sender, EventArgs e)
    {
        SaveSessionObjectToFile(false, _configuration.CompressSessionFiles);
    }

    private void MainMenuSaveAs_Click(object sender, EventArgs e)
    {
        SaveSessionObjectToFile(true, _configuration.CompressSessionFiles);
    }

    private async void OpenFileHandler(object sender, EventArgs e)
    {
        OpenDialog1.Filter = CConsts.HandledFileExtensionsMsg +
            string.Join(";", InternalFileHandledExtensions.ExtensionList.Select(ext => "*." + ext.Name)) + CConsts.WinDependsFilter;

        if (OpenDialog1.ShowDialog() == DialogResult.OK)
        {
            await OpenInputFileAsync(OpenDialog1.FileName);
        }
    }

    private async void ViewRefreshItem_Click(object sender, EventArgs e)
    {
        if (_depends != null)
        {
            var fName = _depends.RootModule.RawFileName;
            await OpenInputFileAsync(fName);
        }
    }
    private void SetOpenInputUiEnabled(bool isEnabled)
    {
        mainMenu.Enabled = isEnabled;
        MainToolBar.Enabled = isEnabled;
        TVModules.Enabled = isEnabled;
        LVModules.Enabled = isEnabled;
    }
}
