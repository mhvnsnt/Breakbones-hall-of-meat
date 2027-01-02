using Wpf.Ui.Controls;

namespace Arena.App;

public partial class MainWindow : FluentWindow
{
    public MainWindow()
    {
        InitializeComponent();
    }

    /// Select a tab by index (used by the headless render harness).
    public void SelectTab(int index)
    {
        if (index >= 0 && index < RootTabs.Items.Count)
            RootTabs.SelectedIndex = index;
    }
}
